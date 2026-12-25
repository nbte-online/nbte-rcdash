/* nbte_keyboard.c - see nbte_keyboard.h. */
#include "nbte_keyboard.h"
#include "nbte_usbdi.h"

/* <time.h>, not in qnxmini.h: some programs that use it bring their own */
struct timespec { long tv_sec; long tv_nsec; };
int clock_gettime(int clock, struct timespec *now);
#define CLOCK_MONOTONIC 2           /* QNX value */

enum { HID_CLASS = 3, HID_BOOT = 1, HID_KEYBOARD = 1 };
enum { HID_SET_IDLE = 0x0a, HID_SET_PROTOCOL = 0x0b, HID_TO_INTERFACE = 0x21 };
enum { DESCRIPTOR_DEVICE = 1, DESCRIPTOR_CONFIG = 2, DESCRIPTOR_INTERFACE = 4, DESCRIPTOR_ENDPOINT = 5 };
/* The keyboard repeats its state this often (in units of 4 ms): a release lost between two reads heals itself. */
#define IDLE_RATE 125
#define WAIT_MS 500
#define REPEAT_FIRST_MS 500
#define REPEAT_NEXT_MS 60
#define REPEAT_LIMIT 200            /* a key held longer than this many repeats is lying on something */
#define CONTROL_MS 1000

struct keyboard {
    UsbDevice *device;
    UsbPipe *control, *reports;
    UsbUrb *urb;                    /* requests on the control pipe */
    UsbTransfer read;               /* the read that is open on the report pipe */
    uint8_t *buffer;                /* memory the USB controller can reach */
    int interface_number;
};

static UsbApi g_usb;
/* The USB library's thread fills g_found, this process's reader takes it. 0: empty, 1: being written, 2: ready. */
static usbd_device_instance_t g_found;
static int g_found_state;
static int g_gone;                  /* the keyboard in use was unplugged */
static usbd_device_instance_t g_used;

static void on_insert(UsbConnection *connection, usbd_device_instance_t *instance)
{
    int empty = 0;
    (void)connection;
    if (!__atomic_compare_exchange_n(&g_found_state, &empty, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
        return;                                     /* one keyboard at a time */
    g_found = *instance;
    __atomic_store_n(&g_found_state, 2, __ATOMIC_RELEASE);
}

static void on_remove(UsbConnection *connection, usbd_device_instance_t *instance)
{
    (void)connection;
    if (instance->bus == g_used.bus && instance->address == g_used.address)
        __atomic_store_n(&g_gone, 1, __ATOMIC_RELEASE);
}

static const char *load_library(void)
{
    static const struct { const char *name; size_t at; } calls[] = {
#define CALL(name) {"usbd_" #name, __builtin_offsetof(UsbApi, name)}
        CALL(connect), CALL(disconnect), CALL(attach), CALL(detach), CALL(select_config), CALL(select_interface),
        CALL(parse_descriptors), CALL(open_pipe), CALL(close_pipe), CALL(alloc_urb), CALL(free_urb), CALL(alloc),
        CALL(free), CALL(setup_vendor), CALL(setup_interrupt), CALL(io), CALL(urb_status), CALL(abort_pipe),
#undef CALL
    };
    void *library = dlopen("libusbdi.so.2", QM_RTLD_NOW), *address;
    unsigned i;
    if (!library)
        return "libusbdi.so.2 is not here";
    for (i = 0; i < sizeof calls / sizeof calls[0]; i++) {
        address = dlsym(library, calls[i].name);
        if (!address)
            return calls[i].name;
        memcpy((char *)&g_usb + calls[i].at, &address, sizeof address);
    }
    return 0;
}

/* The interrupt pipe of the boot keyboard interface; 0 or what failed. */
static const char *open_reports(struct keyboard *keyboard, UsbNode *root, int configs)
{
    int i, j, k;
    for (i = 0; i < configs; i++) {
        UsbNode *config = 0, *node = 0;
        UsbDescriptor *found = g_usb.parse_descriptors(keyboard->device, root, DESCRIPTOR_CONFIG, i, &config);
        int value = found ? found->config.value : 0;
        for (j = 0; found && j < 32; j++) {
            UsbDescriptor *item = g_usb.parse_descriptors(keyboard->device, config, DESCRIPTOR_INTERFACE, j, &node);
            if (!item)
                break;
            if (item->iface.kind != HID_CLASS || item->iface.subclass != HID_BOOT ||
                item->iface.protocol != HID_KEYBOARD)
                continue;
            keyboard->interface_number = item->iface.number;
            if (g_used.config != (uint32_t)value && g_usb.select_config(keyboard->device, (uint8_t)value))
                return "the configuration is refused";
            if (g_usb.select_interface(keyboard->device, item->iface.number, item->iface.alt))
                return "the interface is refused";
            for (k = 0; k <= item->iface.endpoints; k++) {    /* the library counts the control endpoint as 0 */
                UsbDescriptor *end = g_usb.parse_descriptors(keyboard->device, node, DESCRIPTOR_ENDPOINT, k, 0);
                if (end && (end->ep.attributes & 3) == 3 && (end->ep.address & 0x80))
                    return g_usb.open_pipe(keyboard->device, end, &keyboard->reports) ? "no report pipe" : 0;
            }
        }
    }
    return "no keyboard interface";
}

/* A request without data to the keyboard's interface. A keyboard may refuse it and still work. */
static void tell(struct keyboard *keyboard, int request, int value)
{
    if (!g_usb.setup_vendor(keyboard->urb, 0, (uint16_t)request, HID_TO_INTERFACE, (uint16_t)value,
                            (uint16_t)keyboard->interface_number, 0, 0))
        g_usb.io(keyboard->urb, keyboard->control, 0, 0, CONTROL_MS);
}

static const char *open_keyboard(struct keyboard *keyboard, UsbConnection *connection)
{
    UsbDescriptor *about;
    UsbNode *root = 0;
    const char *error;
    memset(keyboard, 0, sizeof *keyboard);
    if (g_usb.attach(connection, &g_used, 0, &keyboard->device))
        return "another program has it";
    about = g_usb.parse_descriptors(keyboard->device, 0, DESCRIPTOR_DEVICE, 0, &root);
    if (!about || g_usb.open_pipe(keyboard->device, about, &keyboard->control))
        return "no control pipe";
    error = open_reports(keyboard, root, about->device.configs);
    if (error)
        return error;
    keyboard->urb = g_usb.alloc_urb(0);
    keyboard->read.urb = g_usb.alloc_urb(0);
    keyboard->buffer = g_usb.alloc(NBTE_KEYS_REPORT);
    if (!keyboard->urb || !keyboard->read.urb || !keyboard->buffer)
        return "no USB memory";
    tell(keyboard, HID_SET_PROTOCOL, 0);
    tell(keyboard, HID_SET_IDLE, IDLE_RATE << 8);
    return 0;
}

static void close_keyboard(struct keyboard *keyboard)
{
    if (!usb_transfer_cancel(&g_usb, &keyboard->read))
        return;                     /* still in use by the library; the end of the process frees it */
    if (keyboard->reports)
        g_usb.close_pipe(keyboard->reports);
    if (keyboard->control)
        g_usb.close_pipe(keyboard->control);
    if (keyboard->urb)
        g_usb.free_urb(keyboard->urb);
    if (keyboard->read.urb)
        g_usb.free_urb(keyboard->read.urb);
    if (keyboard->buffer)
        g_usb.free(keyboard->buffer);
    if (keyboard->device)
        g_usb.detach(keyboard->device);
}

/* One report into the buffer: 1 read, 0 nothing in wait_ms (the read stays open), -1 the keyboard does not answer. */
static int read_report(struct keyboard *keyboard, int wait_ms)
{
    if (!keyboard->read.running) {
        memset(keyboard->buffer, 0, NBTE_KEYS_REPORT);
        if (g_usb.setup_interrupt(keyboard->read.urb, USB_IN | USB_SHORT_OK, keyboard->buffer, NBTE_KEYS_REPORT) ||
            usb_transfer_start(&g_usb, &keyboard->read, keyboard->reports))
            return -1;
    }
    if (!usb_transfer_wait(&keyboard->read, wait_ms))
        return 0;
    return usb_transfer_result(&g_usb, &keyboard->read) >= 3 ? 1 : -1;
}

static int now_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int)((uint32_t)now.tv_sec * 1000u + (uint32_t)now.tv_nsec / 1000000u);
}

/* Reads one keyboard until it is unplugged or stop() says so. */
static void read_keyboard(struct keyboard *keyboard, nbte_key_handler handler, void *context, int (*stop)(void))
{
    struct nbte_keys keys = {{0}, 0, 0, 0, 0};
    int failures = 0, repeats = 0, next = 0, last_stop = now_ms();
    while (failures < 5 && !__atomic_load_n(&g_gone, __ATOMIC_ACQUIRE)) {
        int repeating = keys.held && repeats < REPEAT_LIMIT, wait = WAIT_MS, before = keys.held, got;
        if (repeating) {
            wait = next - now_ms();
            wait = wait < 1 ? 1 : wait;
        }
        got = read_report(keyboard, wait);
        failures = got < 0 ? failures + 1 : 0;
        if (got < 0)
            usleep(100000);
        if (got > 0)
            nbte_keys_report(&keys, keyboard->buffer, handler, context);
        if (keys.held != before) {
            repeats = 0;
            next = now_ms() + REPEAT_FIRST_MS;
        } else if (repeating && now_ms() - next >= 0) {
            nbte_keys_repeat(&keys, handler, context);
            repeats++;
            next = now_ms() + REPEAT_NEXT_MS;
        }
        if (now_ms() - last_stop >= 1000) {
            if (stop())
                return;
            last_stop = now_ms();
        }
    }
}

const char *nbte_keyboard_run(nbte_key_handler handler, void *context, int (*stop)(void),
                              void (*log)(const char *line))
{
    static usbd_device_ident_t match = {~0u, ~0u, HID_CLASS, HID_BOOT, HID_KEYBOARD};
    static usbd_funcs_t callbacks = {3, on_insert, on_remove, 0};
    static usbd_connect_parm_t parameters = {
        .path = USB_IO, .usb = 0x0110, .driver = 0x0101, .match = &match, .callbacks = &callbacks, .wait = 1
    };
    UsbConnection *connection = 0;
    struct keyboard keyboard;
    const char *error = load_library();
    if (error)
        return error;
    if (g_usb.connect(&parameters, &connection))
        return "io-usb does not answer";
    while (!stop()) {
        if (__atomic_load_n(&g_found_state, __ATOMIC_ACQUIRE) != 2) {
            usleep(500000);
            continue;
        }
        g_used = g_found;
        __atomic_store_n(&g_gone, 0, __ATOMIC_RELEASE);
        __atomic_store_n(&g_found_state, 0, __ATOMIC_RELEASE);
        error = open_keyboard(&keyboard, connection);
        if (!error) {
            log("keyboard connected");
            read_keyboard(&keyboard, handler, context, stop);
            if (!stop())
                log("keyboard gone");
        } else {
            log("a keyboard is there, but it cannot be read:");
            log(error);
        }
        close_keyboard(&keyboard);
    }
    g_usb.disconnect(connection);
    return 0;
}
