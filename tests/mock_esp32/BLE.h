// モック (ホスト構文確認専用。実 ESP32 コアではない)
// core 4.0.0 新 BLE API (<BLE.h>) のうち BLEstreamEsp32.h が使う
// 形だけを写したもの。実コアの挙動 (CCCD 自動生成、購読判定、
// MTU 交渉等) はここでは検証できない。
#ifndef MOCK_BLE_H
#define MOCK_BLE_H
#include <stddef.h>
#include <stdint.h>
#include <functional>
#include <memory>
#include <string>

struct BTStatus {
    bool ok;
    explicit BTStatus(bool o = true) : ok(o) {}
    explicit operator bool() const { return ok; }
};
class BLEUUID {
public:
    std::string uuid;
    BLEUUID() {}
    BLEUUID(const char *u) : uuid(u ? u : "") {}
};
enum class BLEProperty : uint8_t {
    Read = 0x02, WriteNR = 0x04, Write = 0x08, Notify = 0x10
};
inline BLEProperty operator|(BLEProperty a, BLEProperty b) {
    return static_cast<BLEProperty>(static_cast<uint8_t>(a) |
                                    static_cast<uint8_t>(b));
}
enum class BLEPermission : uint16_t {
    None = 0, ReadOpen = 1, WriteOpen = 0x10,
    ReadWriteOpen = ReadOpen | WriteOpen
};
class BLEConnInfo {
public:
    uint16_t mtu_value;
    explicit BLEConnInfo(uint16_t m = 23) : mtu_value(m) {}
    uint16_t getMTU() const { return mtu_value; }
};
class BLECharacteristic {
    struct Impl {
        std::string value;
        int notify_count;
        size_t subscribed;
        std::function<void(BLECharacteristic &, const BLEConnInfo &)>
            write_handler;
        Impl() : notify_count(0), subscribed(1) {}
    };
    std::shared_ptr<Impl> impl_;
public:
    BLECharacteristic() {}
    explicit BLECharacteristic(bool valid)
        : impl_(valid ? std::make_shared<Impl>() : NULL) {}
    explicit operator bool() const { return impl_ != NULL; }
    void onWrite(std::function<void(BLECharacteristic &,
                                    const BLEConnInfo &)> h) {
        if (impl_) impl_->write_handler = h;
    }
    // テスト用: 登録済み Write ハンドラを呼ぶ
    void simulate_write(const char *data, size_t len) {
        setValue(reinterpret_cast<const uint8_t *>(data), len);
        if (impl_ && impl_->write_handler) {
            BLEConnInfo conn;
            impl_->write_handler(*this, conn);
        }
    }
    void setValue(const uint8_t *data, size_t len) {
        if (impl_) impl_->value.assign(
            reinterpret_cast<const char *>(data), len);
    }
    const uint8_t *getValue(size_t *length = NULL) const {
        if (!impl_ || impl_->value.empty()) {
            if (length) *length = 0;
            return NULL;
        }
        if (length) *length = impl_->value.size();
        return reinterpret_cast<const uint8_t *>(impl_->value.data());
    }
    BTStatus notify(const uint8_t *data = NULL, size_t length = 0) {
        if (!impl_) return BTStatus(false);
        if (data) setValue(data, length);
        ++impl_->notify_count;
        return BTStatus(true);
    }
    size_t getSubscribedCount() const {
        return impl_ ? impl_->subscribed : 0;
    }
    // テスト用
    int notify_count() const { return impl_ ? impl_->notify_count : 0; }
    void set_subscribed(size_t n) { if (impl_) impl_->subscribed = n; }
};
class BLEService {
    struct Impl {
        BLECharacteristic tx;
        BLECharacteristic rx;
        int created;
        Impl() : tx(true), rx(true), created(0) {}
    };
    std::shared_ptr<Impl> impl_;
public:
    BLEService() {}
    explicit BLEService(bool valid)
        : impl_(valid ? std::make_shared<Impl>() : NULL) {}
    explicit operator bool() const { return impl_ != NULL; }
    BLECharacteristic createCharacteristic(const BLEUUID &,
                                           BLEProperty,
                                           BLEPermission) {
        if (!impl_) return BLECharacteristic();
        return (impl_->created++ == 0) ? impl_->tx : impl_->rx;
    }
};
class BLEServer {
    struct Impl {
        BLEService service;
        std::function<void(BLEServer, const BLEConnInfo &)>
            connect_handler;
        std::function<void(BLEServer, const BLEConnInfo &, uint8_t)>
            disconnect_handler;
        std::function<void(BLEServer, const BLEConnInfo &, uint16_t)>
            mtu_handler;
        Impl() : service(true) {}
    };
    std::shared_ptr<Impl> impl_;
public:
    BLEServer() {}
    explicit BLEServer(bool valid)
        : impl_(valid ? std::make_shared<Impl>() : NULL) {}
    explicit operator bool() const { return impl_ != NULL; }
    void onConnect(std::function<void(BLEServer,
                                      const BLEConnInfo &)> h) {
        if (impl_) impl_->connect_handler = h;
    }
    void onDisconnect(std::function<void(BLEServer,
                                         const BLEConnInfo &,
                                         uint8_t)> h) {
        if (impl_) impl_->disconnect_handler = h;
    }
    void onMtuChanged(std::function<void(BLEServer,
                                         const BLEConnInfo &,
                                         uint16_t)> h) {
        if (impl_) impl_->mtu_handler = h;
    }
    BLEService createService(const BLEUUID &) {
        return impl_ ? impl_->service : BLEService();
    }
    BTStatus start() { return BTStatus(impl_ != NULL); }
    // テスト用
    void simulate_connect(uint16_t mtu) {
        if (impl_ && impl_->connect_handler)
            impl_->connect_handler(*this, BLEConnInfo(mtu));
    }
    void simulate_disconnect() {
        if (impl_ && impl_->disconnect_handler)
            impl_->disconnect_handler(*this, BLEConnInfo(), 0x13);
    }
    void simulate_mtu(uint16_t mtu) {
        if (impl_ && impl_->mtu_handler)
            impl_->mtu_handler(*this, BLEConnInfo(mtu), mtu);
    }
};
class BLEAdvertising {
public:
    void addServiceUUID(const BLEUUID &) {}
    void setScanResponse(bool) {}
    BTStatus start() { return BTStatus(true); }
    BTStatus stop() { return BTStatus(true); }
};
class BLEClass {
public:
    BTStatus begin(const char *) { return BTStatus(true); }
    BLEServer createServer() { return BLEServer(true); }
    BLEAdvertising getAdvertising() { return BLEAdvertising(); }
    BTStatus startAdvertising() { return BTStatus(true); }
    BTStatus stopAdvertising() { return BTStatus(true); }
};
static BLEClass BLE;
#endif
