/* nbte_usbdi.h - declarations of QNX 6.5 libusbdi.so.2 (USBD_VERSION 0x0101), the client library of io-usb.
 * The unit has the library, there is no header for it here: a program opens it with dlopen and fills a UsbApi with
 * dlsym("usbd_<name>"). Users: nbte_keyboard.c and NetLink (USB internet from a phone). Needs root.
 */
#ifndef NBTE_USBDI_H
#define NBTE_USBDI_H
#include "qnxmini.h"

#define USB_IO "/dev/io-usb/io-usb"     /* the stock USB server */
/* transfer flags, and the state in the top byte of urb_status */
enum { USB_OUT = 2, USB_IN = 1, USB_SHORT_OK = 4 };
enum { USB_DONE = 1, USB_TIMEOUT = 4 };

typedef struct usbd_connection UsbConnection;
typedef struct usbd_desc_node UsbNode;
typedef struct usbd_device UsbDevice;
typedef struct usbd_pipe UsbPipe;
typedef struct usbd_urb UsbUrb;

typedef struct { uint32_t vendor, product, kind, subclass, protocol; } usbd_device_ident_t;
typedef struct {
    uint8_t bus, address;
    uint16_t generation;
    usbd_device_ident_t id;
    uint32_t config, interface_no, alt;
} usbd_device_instance_t;
typedef void (*UsbNotify)(UsbConnection *, usbd_device_instance_t *);
typedef struct {
    uint32_t count;
    UsbNotify insert, remove;
    void (*event)(UsbConnection *, usbd_device_instance_t *, uint16_t);
} usbd_funcs_t;
typedef struct {
    const char *path;
    uint16_t usb, driver;
    uint32_t flags;
    int32_t argc;
    char **argv;
    uint32_t event_size;
    usbd_device_ident_t *match;
    usbd_funcs_t *callbacks;
    uint16_t wait;
    uint8_t priority, reserved[13];
} usbd_connect_parm_t;

typedef union {
    struct {
        uint8_t length, type;
        uint16_t version;
        uint8_t kind, subclass, protocol, packet;
        uint16_t vendor, product, revision;
        uint8_t manufacturer, name, serial_index, configs;
    } device;
    struct {
        uint8_t length, type;
        uint16_t total;
        uint8_t interfaces, value, name, attributes, power;
    } config;
    struct { uint8_t length, type, number, alt, endpoints, kind, subclass, protocol, name; } iface;
    struct {
        uint8_t length, type, address, attributes;
        uint16_t packet;
        uint8_t interval;
    } ep;
} UsbDescriptor;

typedef struct {
    int (*connect)(usbd_connect_parm_t *, UsbConnection **);
    int (*disconnect)(UsbConnection *);
    int (*attach)(UsbConnection *, usbd_device_instance_t *, size_t, UsbDevice **);
    int (*detach)(UsbDevice *);
    int (*select_config)(UsbDevice *, uint8_t);
    int (*select_interface)(UsbDevice *, uint8_t, uint8_t);
    UsbDescriptor *(*parse_descriptors)(UsbDevice *, UsbNode *, uint8_t, int, UsbNode **);
    int (*open_pipe)(UsbDevice *, UsbDescriptor *, UsbPipe **);
    int (*close_pipe)(UsbPipe *);
    UsbUrb *(*alloc_urb)(UsbUrb *);
    UsbUrb *(*free_urb)(UsbUrb *);
    void *(*alloc)(size_t);
    void (*free)(void *);
    int (*setup_vendor)(UsbUrb *, uint32_t, uint16_t, uint16_t, uint16_t, uint16_t, void *, uint32_t);
    int (*setup_bulk)(UsbUrb *, uint32_t, void *, uint32_t);
    int (*io)(UsbUrb *, UsbPipe *, void (*)(UsbUrb *, UsbPipe *, void *), void *, uint32_t);
    int (*urb_status)(UsbUrb *, uint32_t *, uint32_t *);
    int (*setup_interrupt)(UsbUrb *, uint32_t, void *, uint32_t);
    int (*abort_pipe)(UsbPipe *);
} UsbApi;

/* A transfer on a bulk or interrupt pipe. usbd_io() waits for the end only on the control pipe; on any other pipe it
 * returns at once, also without a callback, and then nobody learns of the end. Handing the same URB in again, or
 * closing the pipe, while the transfer still runs can crash io-usb, and with it every USB device of the unit (CarPlay
 * too). So: start, wait, take the result; cancel before the pipe is closed. */
typedef struct {
    UsbUrb *urb;
    UsbPipe *pipe;
    int running;            /* cleared by the USB library's thread */
} UsbTransfer;

#define USB_NO_TIMEOUT 0xffffffffu      /* 0xfffffffe is not "no timeout": the end is then never reported */

static inline void usb_transfer_ended(UsbUrb *urb, UsbPipe *pipe, void *transfer)
{
    (void)urb;
    (void)pipe;
    __atomic_store_n(&((UsbTransfer *)transfer)->running, 0, __ATOMIC_RELEASE);
}

/* Starts what a setup call put into transfer->urb; 0 on success. */
static inline int usb_transfer_start(const UsbApi *usb, UsbTransfer *transfer, UsbPipe *pipe)
{
    int error;
    if (__atomic_load_n(&transfer->running, __ATOMIC_ACQUIRE))
        return -1;
    transfer->pipe = pipe;
    __atomic_store_n(&transfer->running, 1, __ATOMIC_RELEASE);
    error = usb->io(transfer->urb, pipe, usb_transfer_ended, transfer, USB_NO_TIMEOUT);
    if (error)
        __atomic_store_n(&transfer->running, 0, __ATOMIC_RELEASE);
    return error;
}

/* 1 when the transfer is over, 0 when it still runs after wait_ms. */
static inline int usb_transfer_wait(UsbTransfer *transfer, int wait_ms)
{
    int step = 1;
    while (__atomic_load_n(&transfer->running, __ATOMIC_ACQUIRE)) {
        if (wait_ms <= 0)
            return 0;
        step = step < wait_ms ? step : wait_ms;
        usleep((unsigned)step * 1000);
        wait_ms -= step;
        step = step < 8 ? step * 2 : 8;
    }
    return 1;
}

/* The bytes moved by a transfer that is over, -1 when it failed. */
static inline int usb_transfer_result(const UsbApi *usb, const UsbTransfer *transfer)
{
    uint32_t status = 0, length = 0;
    usb->urb_status(transfer->urb, &status, &length);
    return status >> 24 == USB_DONE ? (int)length : -1;
}

/* Ends a running transfer. 0: the pipe may not be closed and the memory not freed, the library still uses them. */
static inline int usb_transfer_cancel(const UsbApi *usb, UsbTransfer *transfer)
{
    if (!__atomic_load_n(&transfer->running, __ATOMIC_ACQUIRE))
        return 1;
    usb->abort_pipe(transfer->pipe);
    return usb_transfer_wait(transfer, 1000);
}
#endif
