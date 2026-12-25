// bmw_pluginapp.hpp - the slice of BMW's RHMI app framework (libAppFramework.A.so / libCoreFramework.A.so) that our
// HMI plugins use. Declarations only: they produce the mangled names the car's libraries export. PluginApp is built
// with the framework constructor, gets a copy of the PluginApp vtable with onInit / onError / onFinalize replaced,
// models are updated on the app thread only (handlers and posted Runnables). Freestanding: no libc / libstdc++ headers.
//
// Sources of the ABI facts: the firmware's dynamic symbol tables (llvm-nm -D) and disassembly of the exported
// functions (tools/weather/armdis.py). Every symbol this header relies on is checked against the firmware libraries
// by apps/sdk/check_symbols.py (probe: apps/sdk/tests/header_probe.cpp).
#ifndef BMW_PLUGINAPP_HPP
#define BMW_PLUGINAPP_HPP

#include <stddef.h>
#include <stdint.h>

inline void* operator new(size_t, void* p) noexcept { return p; }
void* operator new(size_t n);                    // libstdc++ in HmiMain3D (_Znwj)
void operator delete(void* p) noexcept;          // libstdc++ in HmiMain3D (_ZdlPv)

namespace bmw {

class IDispatcher;
class Bundle;
class Runnable;                                  // vtable: ~D1, ~D0, void run()
template <typename T> class BasicString;

// Parcel (libCoreFramework): a growable big-endian byte buffer with a read cursor. Layout from Parcel::Parcel()
// (0xbdc4): { u8* data; u32 size; u32 capacity; allocator*; u32 readPos } = 20 bytes; we reserve 32. The reads are
// const but advance readPos; each returns false (and leaves the output alone) when not enough bytes remain
// (readInt32 0xc0e8, readBool 0xbe94: one byte, non-zero = true). Handlers get the Parcel as const&: read it once,
// in order.
class Parcel {
public:
    Parcel();                                         // empty, for write*()
    explicit Parcel(bool value);
    explicit Parcel(int value);
    explicit Parcel(unsigned value);
    explicit Parcel(float value);
    explicit Parcel(const BasicString<char>& value);  // _ZN3bmw6ParcelC1ERKNS_11BasicStringIcEE
    Parcel(const unsigned char* data, unsigned size); // copies the bytes
    Parcel(const Parcel& other);                      // libAppFramework: _ZN3bmw6ParcelC1ERKS0_
    ~Parcel();

    void writeBool(bool value);
    void writeInt32(int value);
    void writeUInt32(unsigned value);
    void writeFloat32(float value);
    void writeString(const BasicString<char>& value);
    void writeData(const unsigned char* data, unsigned size);

    bool readBool(bool& value) const;
    bool readInt32(int& value) const;
    bool readUInt32(unsigned& value) const;
    bool readInt16(short& value) const;
    bool readUInt8(unsigned char& value) const;
    bool readFloat32(float& value) const;
    bool readString(BasicString<char>& value) const;  // returns true (StringEncoder::readString 0xe370)
    bool readData(unsigned char* dst, unsigned size) const;

    unsigned size() const;                            // bytes written (field 1)
    unsigned dataAvail() const;                       // size - readPos
    const unsigned char* getRawData() const;          // field 0, may be NULL when empty
    void setDataPos(unsigned pos);                    // rewind the read cursor
private:
    Parcel& operator=(const Parcel&);                 // not exported: no assignment
    unsigned char m_storage[32];
};

enum RHMIInterfaceVersion { RHMI_INTERFACE_VERSION_1 = 1 };

template <typename T> class BasicString {
public:
    BasicString(const T* s);
    BasicString(const BasicString& other);
    ~BasicString();
    BasicString& operator=(const BasicString& other);   // libCoreFramework: _ZN3bmw11BasicStringIcEaSERKS1_
    const T* raw() const { return m_data; }
private:
    T* m_data;
};

template <typename R, typename A1, typename A2, typename A3, typename A4> struct Delegate {
    void* object;
    R (*stub)(void* object, A1 a1);
};
typedef Delegate<bool, const Parcel&, void, void, void> ActionDelegate;
// Car Data Service value: UTF-16 JSON text such as {"RPMSpeed":850}, without the property's name (one stub per
// property). The first call carries the current state, later ones only changes.
typedef Delegate<bool, const BasicString<unsigned short>&, void, void, void> CdsDelegate;

// Variant / Map<unsigned, Variant> (ABI from community/ID6Term/src/bmw_rhmi.hpp, car-proven, plus HmiMain3D):
//   Variant = one pointer to an IObjectContainer { vtable ~D1, ~D0, int type() const, clone() const; T value }.
//   type(): 0x10 int, 0x13 bool (HmiMain3D ObjectContainer<int>/<bool> vtables 0x382bd48 / 0x382bd98, typeId at
//   0x239d710 / 0x239d6f0), 0x22 BasicString<char>. ~Variant deletes the container through slot 1.
//   Map: { assoc** table; u32 hashSize 17; u32 count; assoc* free; block* blocks; u32 blockSize 10 }, the
//   constructor is inline in BMW code (libAppFramework 0x70d4); operator[] / ~Map are weak exports.
class Variant {
public:
    class IObjectContainer {
    public:
        virtual ~IObjectContainer() {}
        virtual int type() const = 0;
        virtual IObjectContainer* clone() const = 0;
    };
    template <typename T> class ObjectContainer : public IObjectContainer {
    public:
        explicit ObjectContainer(const T& v) : m_value(v) {}
        virtual int type() const;
        virtual IObjectContainer* clone() const { return new ObjectContainer<T>(m_value); }
    private:
        T m_value;
    };
    enum { kTypeInt = 0x10, kTypeBool = 0x13, kTypeString = 0x22, kTypeWString = 0x25 };
    ~Variant();                                  // _ZN3bmw7VariantD1Ev
    IObjectContainer* m_obj;
};
template <> inline int Variant::ObjectContainer<int>::type() const { return kTypeInt; }
template <> inline int Variant::ObjectContainer<bool>::type() const { return kTypeBool; }
template <> inline int Variant::ObjectContainer< BasicString<char> >::type() const { return kTypeString; }
// UTF-16 string (type 0x25, HmiMain3D vtable 0x382bd20). libCoreFramework exports BasicString<unsigned short>'s
// constructor from a pointer and its destructor, not its copy constructor: this container is built from the
// characters and clones through them.
template <> class Variant::ObjectContainer< BasicString<unsigned short> > : public Variant::IObjectContainer {
public:
    explicit ObjectContainer(const unsigned short* s) : m_value(s) {}
    virtual int type() const { return kTypeWString; }
    virtual IObjectContainer* clone() const { return new ObjectContainer(m_value.raw()); }
private:
    BasicString<unsigned short> m_value;
};

template <typename K, typename V> class Map {
public:
    Map() : m_table(0), m_hashSize(17), m_count(0), m_free(0), m_blocks(0), m_blockSize(10) {}
    ~Map();                                      // _ZN3bmw3MapIjNS_7VariantEED1Ev
    V& operator[](const K& key);                 // _ZN3bmw3MapIjNS_7VariantEEixERKj (inserts when missing)
    struct Assoc { Assoc* next; unsigned hash; K key; V value; };
    // Read-only lookup over every bucket (independent of the hash function); NULL when absent.
    const V* find(const K& key) const {
        if (!m_table) return 0;
        for (unsigned b = 0; b < m_hashSize; ++b)
            for (const Assoc* a = static_cast<Assoc**>(m_table)[b]; a; a = a->next)
                if (a->key == key) return &a->value;
        return 0;
    }
    // Visits every (key, value) pair, bucket order (for logging unknown argument maps).
    template <typename F> void each(F f) const {
        if (!m_table) return;
        for (unsigned b = 0; b < m_hashSize; ++b)
            for (const Assoc* a = static_cast<Assoc**>(m_table)[b]; a; a = a->next) f(a->key, a->value);
    }
private:
    void* m_table;
    unsigned m_hashSize, m_count;
    void* m_free;
    void* m_blocks;
    unsigned m_blockSize;
};

// raListModel content: an array of `columns` Maps, one per column, each keyed by row index (libCoreFramework
// DataTableBase rows() 0xaa78 takes the largest column count, at() 0xab78 asserts column < columns). Passing fewer
// Maps than columns makes rows() read garbage (HmiMain3D: vector::reserve length_error). The table only points at the
// Maps; keep them alive until updateModel returns.
class DataTableBase {
public:
    DataTableBase(Map<unsigned, Variant>* columnMaps, unsigned columns);   // _ZN3bmw13DataTableBaseC1EPNS_3MapIjNS_7VariantEEEj
private:
    unsigned char m_storage[16];
};

typedef Delegate<bool, const Map<unsigned, Variant>&, void, void, void> MapDelegate;

// Component properties (setProperty): 1 enabled, 2 selectable, 3 visible, 8 busy ring (LABEL_WAITINGANIMATION).
enum { kPropEnabled = 1, kPropSelectable = 2, kPropVisible = 3, kPropBusy = 8 };

const size_t kPluginAppStorage = 0x200;

// The byte buffer inside Image: { vptr; data; position; size; heap; growth step }, 0x18 bytes (constructor 0xa314).
class BufferStream {
public:
    ~BufferStream();                                                                // _ZN3bmw12BufferStreamD1Ev
private:
    unsigned char m_storage[0x18];
};

// PNG bytes for a raImageModel (image component). The constructor (0xb8e4) copies the bytes into m_stream, so the
// caller may free them at once; without the destructor every picture stays in the HMI's memory. The constructor leaves
// m_flag unset: build the object in zeroed storage (nbte::showPng does).
class Image {
public:
    Image(const unsigned char* data, unsigned size);                                // _ZN3bmw5ImageC1EPKhj
private:
    BasicString<char> m_name;
    BufferStream m_stream;
    bool m_flag;
};
typedef char ImageSizeCheck[sizeof(void*) != 4 || sizeof(Image) == 0x20 ? 1 : -1];

// TextDB / ImageDB references for textIdModel / imageIdModel (manifest TextDBFile / ImageDBFile). Both derive from
// bmw::ID = { u32 id; u32 kind } (ID::ID(unsigned, unsigned) 0xb584); the one-argument constructors set kind 40
// (TextID 0xd1c0) and 43 (ImageID 0xb5e8). Plain 8-byte values, safe on the stack.
class TextID {
public:
    explicit TextID(unsigned id);
    unsigned id() const { return m_id; }
private:
    unsigned m_id, m_kind;
};
class ImageID {
public:
    explicit ImageID(unsigned id);
    unsigned id() const { return m_id; }
private:
    unsigned m_id, m_kind;
};

// List-cell types (HmiMain3D DataTableBase cell converter 0x239507c): ImageID 0x2b -> remote ImageDB id, TextID 0x28
// (likely), bmw::Image 0x37 is not wrappable here (size unknown). The container is { vptr; T value @+4 }.
template <> inline int Variant::ObjectContainer<ImageID>::type() const { return 0x2b; }
template <> inline int Variant::ObjectContainer<TextID>::type() const { return 0x28; }

// Preinstalled (theme) picture for an asset-typed widget param: the value is an HMI resource handle such as
// 0x5000040D. Wire type 87 becomes internal PREINST_IMAGE_ID (converter case 87 -> 0x239eed8), which
// CRemoteAppListModel::convertToAsset (0x10e482c) passes through when the handle is a bitmap. Same { id; kind }
// layout as ImageID, built locally because the firmware has no exported constructor for it.
struct PreinstImageID {
    explicit PreinstImageID(unsigned handle) : m_id(handle), m_kind(87) {}
    unsigned m_id, m_kind;
};
template <> inline int Variant::ObjectContainer<PreinstImageID>::type() const { return 87; }

class PluginApp {
public:
    PluginApp(IDispatcher& dispatcher, BasicString<char> name, unsigned major, unsigned minor,
              RHMIInterfaceVersion rhmi, const Bundle& params, const Bundle& config);
    void addHandler(unsigned actionId, const ActionDelegate& handler);              // raAction
    void addHandler(unsigned id, unsigned type, const ActionDelegate& handler);     // state notification, kHandlerFocus / kHandlerShown
    void addHandlerWithMap(unsigned actionId, const MapDelegate& handler);           // raAction args, list row = {1 -> index}
    // CDS (libAppFramework exports both; names such as "engine.RPMSpeed", "driving.gear"; register ~1.5 s after onInit)
    void cdsAddPropertyChangedEventHandler(BasicString<char>& property, unsigned id, const CdsDelegate& handler);
    void cdsRemovePropertyChangedEventHandler(BasicString<char>& property);
    void removeHandler(unsigned actionId);
    void removeHandler(unsigned id, unsigned type);
    void post(Runnable* runnable, unsigned delayMs);
    void triggerEvent(unsigned eventId);                                            // XML <events>
    void triggerEvent(unsigned eventId, const Parcel& params);
    void triggerEventWithMap(unsigned eventId, const Map<unsigned, Variant>& params);  // libAppFramework 0x54c8
    void updateModel(unsigned modelId, const char* text);                           // raDataModel
    void updateModel(unsigned modelId, const BasicString<char>& text);              // raDataModel
    void updateModel(unsigned modelId, const BasicString<unsigned short>& text);    // raDataModel, UTF-16: shown whole
    void updateModel(unsigned modelId, const DataTableBase& table);                 // raListModel
    void updateModel(unsigned modelId, const Image& image);                         // raImageModel
    void updateModel(unsigned modelId, const TextID& text);                         // textIdModel
    void updateModel(unsigned modelId, const ImageID& image);                       // imageIdModel
    // Scalar models (raIntModel, raGaugeModel position, raBoolModel). Each overload forwards to its own slot of the
    // comm adapter (PluginApp+88; vtable +24 bool, +44 unsigned, +48 int, +52 float), so the HMI sees the C++ type:
    // pick the overload that matches the model, int for raIntModel / raGaugeModel, bool for raBoolModel.
    void updateModel(unsigned modelId, int value);
    void updateModel(unsigned modelId, unsigned value);
    void updateModel(unsigned modelId, bool value);
    void updateModel(unsigned modelId, float value);
    void updateModel(unsigned modelId, const Parcel& value, unsigned char type);    // raw: type tag + payload
    void updateModelWithMap(unsigned modelId, const Map<unsigned, Variant>& values);
    void setProperty(unsigned componentId, unsigned propertyId, const Parcel& value);
    void setPropertyWithMap(unsigned componentId, unsigned propertyId, const Map<unsigned, Variant>& values);
    bool onInit();
    void onFinalize();
private:
    unsigned char m_storage[kPluginAppStorage];
};

enum { kSlotOnError = 21, kSlotOnInit = 22, kSlotOnFinalize = 23, kVtblSlots = 34 };
// addHandler(id, type, ...) notification types for an hmiState (a plugin usually registers both; the Parcel
// carries one bool): 1 = focus gained / lost, 11 = state shown / hidden.
enum { kHandlerFocus = 1, kHandlerShown = 11 };

} // namespace bmw

// Entry point looked up by ManagedPluginApp::init (dlsym "pluginAppInfo").
extern "C" struct PluginAppInfo {
    uint16_t versionMajor;
    uint16_t versionMinor;
    const char* name;
    const char* vendor;
    uint32_t rhmiInterfaceVersion;
    bmw::PluginApp* (*create)(bmw::IDispatcher&, const char*, const bmw::Bundle&, const bmw::Bundle&);
    void (*destroy)(void*);
};

#endif
