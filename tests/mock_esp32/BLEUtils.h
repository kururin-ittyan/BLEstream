// モック (ホスト構文確認専用。実 ESP32 コアではない)
#ifndef MOCK_BLEUTILS_H
#define MOCK_BLEUTILS_H
#include <stddef.h>
#include <stdint.h>
#include <string>
// core 3.3.13 の getValue() は Arduino String を返す。その形のモック。
class String {
    std::string s;
public:
    String() {}
    explicit String(const std::string &v) : s(v) {}
    const char *c_str() const { return s.c_str(); }
    unsigned int length() const { return static_cast<unsigned int>(s.size()); }
};
class BLEDescriptor {
public:
    virtual ~BLEDescriptor() {}
};
class BLECharacteristicCallbacks {
public:
    virtual ~BLECharacteristicCallbacks() {}
    virtual void onWrite(class BLECharacteristic *) {}
};
class BLECharacteristic {
public:
    static const uint32_t PROPERTY_NOTIFY = 1 << 0;
    static const uint32_t PROPERTY_WRITE = 1 << 1;
    static const uint32_t PROPERTY_WRITE_NR = 1 << 2;
    std::string value;
    int notify_count;
    BLECharacteristic() : notify_count(0), descriptor(NULL) {}
    BLEDescriptor *descriptor;
    void addDescriptor(BLEDescriptor *d) { descriptor = d; }  // 所有はスタック側 (実コアと同じ前提。delete しない)
    void setCallbacks(BLECharacteristicCallbacks *) {}
    void setValue(uint8_t *data, size_t len) {
        value.assign(reinterpret_cast<const char *>(data), len);
    }
    String getValue() { return String(value); }
    void notify() { ++notify_count; }
};
class BLEService {
public:
    BLECharacteristic tx;
    BLECharacteristic rx;
    int created;
    BLEService() : created(0) {}
    BLECharacteristic *createCharacteristic(const char *, uint32_t) {
        return (created++ == 0) ? &tx : &rx;
    }
    void start() {}
};
class BLEServerCallbacks {
public:
    virtual ~BLEServerCallbacks() {}
    virtual void onConnect(class BLEServer *) {}
    virtual void onDisconnect(class BLEServer *) {}
};
class BLEServer {
public:
    BLEService service;
    void setCallbacks(BLEServerCallbacks *) {}
    BLEService *createService(const char *) { return &service; }
};
class BLEAdvertising {
public:
    void addServiceUUID(const char *) {}
    void setScanResponse(bool) {}
    void stop() {}
};
#endif
