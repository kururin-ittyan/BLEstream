// BLEstreamEsp32.h - ESP32 アダプタ (opt-in)
// ESP32 Arduino コア同梱 BLE スタックを BLEstream の輸送概念
// (Stack) に適合させる薄い層。接続管理・再広告・バッファはコア
// (BLEstream.h) の担当で、ここは操作の写像とコールバックの
// フラグ化だけを行う。
//
// 対応コア (API が大きく違うため ESP_ARDUINO_VERSION で分岐する):
// - core 4.0.0 以降: 新 BLE API (<BLE.h>、BLE.begin() /
//   BLE.createServer()、ハンドル型 BLEServer / BLEService /
//   BLECharacteristic、BLEProperty / BLEPermission)。
//   旧 BLEDevice / BLE2902.h は削除されている。Notify 特性の
//   CCCD (0x2902) はスタックが自動生成するため、手動で
//   BLE2902 を付ける必要はない (付ける API 自体が無い)。
// - core 3.3.13 以前: 旧 BLE API (<BLEDevice.h> 等、ポインタ型、
//   PROPERTY_* 定数)。Notify 特性には BLE2902 (CCCD) を明示的に
//   付ける (従来どおり)。
//
// Notify / CCCD の意味論 (両コアで統一):
// - Central が接続していても Notify を購読 (CCCD 有効化) して
//   いなければ notify() は false を返し、コアが送信チャンクを
//   pending 保持して fail (Error::Transport) を立てる。購読後に
//   clear() して flush() すれば保持分が送れる。購読前のデータを
//   黙って捨てることはしない。
//   (core 4.0.0: getSubscribedCount() > 0、
//    core 3.3.13: BLE2902::getNotifications() で判定)
// - TX 特性は Notify のみ (Read なし)。RX 特性は Write /
//   Write Without Response 両対応、暗号化なし (Open)。
//   ペアリング必須にしたい場合は本アダプタでは扱わない。
//
// 使い方:
//   #include "RAMstream.h"
//   #include "BLEstream.h"
//   #include "BLEstreamEsp32.h"
//
//   blestream::Esp32Stack stack(kServiceUuid, kTxUuid, kRxUuid);
//   blestream::Peripheral<blestream::Esp32Stack, 128, 128> ble(stack);
//
// UUID は利用側が生成して渡す (文字列ポインタ保持のみ、コピー
// しない)。プレースホルダのまま公開製品に使わないこと。
//
// コールバックの扱い: スタックのコールバック (接続/切断/Write)
// では接続フラグ・MTU と固定長受信キューへのコピーだけを行い、
// ストリーム状態には触らない。状態遷移はコアが poll() で
// フラグを照会して進める (ホスト検証と意味論を一致させるため)。
//
// 注意・未検証 (正直に):
// - ESP32 以外で include すると #error で止める (NimBLE 用は
//   別アダプタとして追加する)。
// - 実機未検証。core 4.0.0 は実コンパイル確認済み、core 3.3.13
//   は CI の実コンパイルで確認する (README の検証状況参照)。
//   広告・接続・購読・MTU 交渉の実挙動は未保証。
// - mtu(): core 4.0.0 では接続コールバック / MTU 変更
//   コールバックで得た交渉済み MTU を返す (未接続・不明は 0 で、
//   コアが既定 23 とみなす)。core 3.3.13 では照会方法を実機で
//   確認していないため常に 0 (既定 23 前提、ペイロード 20
//   バイト分割。安全側)。
// - disconnect() は広告停止のみで、既存接続の能動切断は未実装
//   (stop() 後も相手が接続したままなら相手側の切断を待つ)。
// - 受信キューはコールバック文脈と loop 文脈の両方から触る。
//   RAMstream はスレッド/割り込み安全性を保証しないため、実機
//   確認時に競合の有無を検証すること。溢れた受信は数えて捨てる
//   (dropped_rx_bytes で観測可能。黙殺しない)。
// - 初期化 (start_advertising の初回) が途中で失敗した場合、
//   initialized は立てず false を返す。再試行でスタック側に
//   既存サービスが残っている場合の挙動は実機未検証。
#ifndef BLESTREAM_ESP32_H
#define BLESTREAM_ESP32_H

#if !defined(ARDUINO_ARCH_ESP32)
#error "BLEstreamEsp32.h requires the ESP32 Arduino core (ARDUINO_ARCH_ESP32)"
#else

#include <esp_arduino_version.h>

#if defined(ESP_ARDUINO_VERSION) && \
    ESP_ARDUINO_VERSION >= ESP_ARDUINO_VERSION_VAL(4, 0, 0)
#define BLESTREAM_ESP32_CORE4 1
#else
#define BLESTREAM_ESP32_CORE4 0
#endif

#if BLESTREAM_ESP32_CORE4
#include <BLE.h>
#else
#include <BLE2902.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <string>
#endif

#include <stddef.h>
#include <stdint.h>

#include "BLEstream.h"
#include "RAMstream.h"

namespace blestream {

struct Esp32Stack {
    // UUID 文字列はコピーしない (長生きする文字列を渡すこと)
    const char *service_uuid;
    const char *tx_uuid;  // Notify (Peripheral -> Central)
    const char *rx_uuid;  // Write  (Central -> Peripheral)

    bool initialized;
    volatile bool connected_flag;  // コールバックが立てる
    uint32_t dropped_rx_bytes;     // 受信キュー溢れで捨てた量
    ramstream::RingBuffer<256> rx_queue;

#if BLESTREAM_ESP32_CORE4
    BLEServer server;
    BLEService service;
    BLECharacteristic tx_char;
    BLECharacteristic rx_char;
    volatile uint16_t negotiated_mtu;  // 0 = 不明

    Esp32Stack(const char *service, const char *tx, const char *rx)
        : service_uuid(service), tx_uuid(tx), rx_uuid(rx),
          initialized(false), connected_flag(false),
          dropped_rx_bytes(0), negotiated_mtu(0) {}

    bool start_advertising(const char *device_name) {
        if (!initialized) {
            // デバイス名は初回 begin 時のみ反映される
            if (!BLE.begin(device_name)) return false;
            server = BLE.createServer();
            if (!server) return false;
            server.onConnect(
                [this](BLEServer, const BLEConnInfo &conn) {
                    connected_flag = true;
                    negotiated_mtu = conn.getMTU();
                });
            server.onDisconnect(
                [this](BLEServer, const BLEConnInfo &, uint8_t) {
                    connected_flag = false;
                    negotiated_mtu = 0;
                    // 再広告はコアが poll() で行う (ここでは始めない)
                });
            server.onMtuChanged(
                [this](BLEServer, const BLEConnInfo &, uint16_t mtu) {
                    negotiated_mtu = mtu;
                });
            service = server.createService(BLEUUID(service_uuid));
            if (!service) return false;
            // Notify のみ。CCCD (0x2902) はスタックが自動生成する。
            tx_char = service.createCharacteristic(
                BLEUUID(tx_uuid), BLEProperty::Notify,
                BLEPermission::None);
            rx_char = service.createCharacteristic(
                BLEUUID(rx_uuid),
                BLEProperty::Write | BLEProperty::WriteNR,
                BLEPermission::WriteOpen);
            if (!tx_char || !rx_char) return false;
            rx_char.onWrite(
                [this](BLECharacteristic &chr, const BLEConnInfo &) {
                    size_t len = 0;
                    const uint8_t *data = chr.getValue(&len);
                    if (data == NULL) len = 0;
                    queue_received(data, len);
                });
            if (!server.start()) return false;
            BLEAdvertising advertising = BLE.getAdvertising();
            advertising.addServiceUUID(BLEUUID(service_uuid));
            advertising.setScanResponse(true);
            initialized = true;
            return static_cast<bool>(advertising.start());
        }
        return static_cast<bool>(BLE.startAdvertising());
    }

    void stop_advertising() {
        if (initialized) BLE.stopAdvertising();
    }

    bool notify(const uint8_t *data, size_t len) {
        if (!connected_flag || !tx_char) return false;
        // 未購読なら送らず false (pending 保持はコア側)。
        if (tx_char.getSubscribedCount() == 0) return false;
        return static_cast<bool>(tx_char.notify(data, len));
    }

    uint16_t mtu() { return negotiated_mtu; }

#else  // core 3.3.13 以前 (旧 BLE API)

    BLEServer *server;
    BLECharacteristic *tx_char;
    BLECharacteristic *rx_char;
    BLE2902 *tx_cccd;  // Notify 購読状態の判定用 (所有はスタック側)

    struct ServerCallbacks : BLEServerCallbacks {
        Esp32Stack *owner;
        explicit ServerCallbacks(Esp32Stack *o) : owner(o) {}
        void onConnect(BLEServer *) { owner->connected_flag = true; }
        void onDisconnect(BLEServer *) {
            owner->connected_flag = false;
            // 再広告はコアが poll() で行う (ここでは始めない)
        }
    };
    struct RxCallbacks : BLECharacteristicCallbacks {
        Esp32Stack *owner;
        explicit RxCallbacks(Esp32Stack *o) : owner(o) {}
        void onWrite(BLECharacteristic *pCharacteristic) {
            // 値のコピーだけ行う。状態遷移はコアの poll() 担当。
            // core 3.3.13 の getValue() は Arduino String を返す
            const String value = pCharacteristic->getValue();
            owner->queue_received(
                reinterpret_cast<const uint8_t *>(value.c_str()),
                value.length());
        }
    };
    ServerCallbacks server_callbacks;
    RxCallbacks rx_callbacks;

    Esp32Stack(const char *service, const char *tx, const char *rx)
        : service_uuid(service), tx_uuid(tx), rx_uuid(rx),
          initialized(false), connected_flag(false),
          dropped_rx_bytes(0), server(NULL), tx_char(NULL),
          rx_char(NULL), tx_cccd(NULL), server_callbacks(this),
          rx_callbacks(this) {}

    bool start_advertising(const char *device_name) {
        if (!initialized) {
            // デバイス名は初回 init 時のみ反映される
            BLEDevice::init(device_name);
            server = BLEDevice::createServer();
            if (server == NULL) return false;
            server->setCallbacks(&server_callbacks);
            BLEService *service = server->createService(service_uuid);
            if (service == NULL) return false;
            tx_char = service->createCharacteristic(
                tx_uuid, BLECharacteristic::PROPERTY_NOTIFY);
            rx_char = service->createCharacteristic(
                rx_uuid, BLECharacteristic::PROPERTY_WRITE |
                             BLECharacteristic::PROPERTY_WRITE_NR);
            if (tx_char == NULL || rx_char == NULL) return false;
            tx_cccd = new BLE2902();
            tx_char->addDescriptor(tx_cccd);
            rx_char->setCallbacks(&rx_callbacks);
            service->start();
            BLEAdvertising *advertising = BLEDevice::getAdvertising();
            advertising->addServiceUUID(service_uuid);
            advertising->setScanResponse(true);
            initialized = true;
        }
        BLEDevice::startAdvertising();
        return true;
    }

    void stop_advertising() {
        if (initialized) BLEDevice::getAdvertising()->stop();
    }

    bool notify(const uint8_t *data, size_t len) {
        if (!connected_flag || tx_char == NULL) return false;
        // 未購読なら送らず false (pending 保持はコア側)。
        if (tx_cccd == NULL || !tx_cccd->getNotifications())
            return false;
        tx_char->setValue(const_cast<uint8_t *>(data), len);
        tx_char->notify();
        return true;
    }

    // 交渉済み MTU の照会は実機確認後に実装する。不明 = 0。
    uint16_t mtu() { return 0; }

#endif  // BLESTREAM_ESP32_CORE4

    void disconnect() {
        // 未実装: 能動切断は実機確認後に実装する (冒頭参照)。
        // ここでは広告停止のみ行い、既存接続は相手側切断を待つ。
        stop_advertising();
    }

    bool is_connected() { return connected_flag; }

    size_t read_received(uint8_t *buf, size_t cap) {
        const size_t done = rx_queue.read(buf, cap);
        rx_queue.clear();  // 状態はコア側で一元管理
        return done;
    }

    // コールバック文脈から呼ぶ。コピーだけ行い状態遷移はしない。
    void queue_received(const uint8_t *data, size_t len) {
        const size_t done =
            (data == NULL) ? 0 : rx_queue.write(data, len);
        rx_queue.clear();  // 状態はコア側で一元管理
        dropped_rx_bytes += static_cast<uint32_t>(len - done);
    }
};

} // namespace blestream

#endif // ARDUINO_ARCH_ESP32
#endif // BLESTREAM_ESP32_H
