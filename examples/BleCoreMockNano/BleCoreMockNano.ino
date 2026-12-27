// BLEstream コア最小スケッチ (Nano + モックスタック)
// BLE ハードウェアの無いボードでも、接続状態遷移コアと
// RAMstream 中継バッファが実コアでコンパイルできることの確認用
// (検証層②)。実 BLE 通信はしない。
//
// ビルド例: arduino-cli compile --fqbn arduino:avr:nano --library . examples/BleCoreMockNano
#include "RAMstream.h"
#include "BLEstream.h"

// モックスタック: 広告開始の2秒後に接続したことにする。
// Notify はバイト数を数えるだけ、受信は無し。
struct MockStack {
    uint32_t advertise_start_ms;
    bool advertising;
    uint32_t sent_bytes;
    uint32_t sent_notifies;

    MockStack() : advertise_start_ms(0), advertising(false),
                  sent_bytes(0), sent_notifies(0) {}

    bool start_advertising(const char *) {
        advertising = true;
        advertise_start_ms = millis();
        return true;
    }
    void stop_advertising() { advertising = false; }
    void disconnect() { advertising = false; }
    bool is_connected() {
        return advertising && millis() - advertise_start_ms >= 2000;
    }
    uint16_t mtu() { return 0; }  // 不明 → 既定23
    bool notify(const uint8_t *, size_t len) {
        sent_bytes += len;
        ++sent_notifies;
        return true;
    }
    size_t read_received(uint8_t *, size_t) { return 0; }
};

static MockStack stack;
static blestream::Peripheral<MockStack, 64, 64> ble(stack);
static uint32_t last_send_ms = 0;
static uint8_t counter = 0;

void setup() {
    Serial.begin(115200);
    ble.begin("BLEstream-mock", millis());
    Serial.println("advertising (mock)...");
}

void loop() {
    const uint32_t now = millis();
    ble.poll(now);
    if (ble.connected() && now - last_send_ms >= 1000) {
        last_send_ms = now;
        ble << counter++;
        ble.flush();
        Serial.print("notifies=");
        Serial.print(stack.sent_notifies);
        Serial.print(" bytes=");
        Serial.println(stack.sent_bytes);
    }
    if (!ble) {
        Serial.print("stream fail, error=");
        Serial.println(static_cast<int>(ble.last_error()));
        ble.clear();
    }
}
