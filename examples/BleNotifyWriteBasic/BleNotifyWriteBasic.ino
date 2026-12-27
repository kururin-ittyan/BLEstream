// BLEstream 最小スケッチ (ESP32 向け)
// Peripheral として広告し、スマホ/PC の BLE スキャナアプリから
// 接続されると、1秒ごとにカウンタを Notify で送り、Write で
// 受けたバイトをシリアルへ出す。切断時は自動で再広告する。
//
// UUID はプレースホルダ。自分の製品用に生成し直すこと
// (uuidgen 等)。プレースホルダのまま公開しないこと。
//
// 注意: 実機未検証 (README の検証状況参照)。ESP32 core 4.0.0 で
// 実コンパイル確認済み、core 3.3.13 は CI で確認する。
//
// ビルド例: arduino-cli compile --fqbn esp32:esp32:esp32 --library . examples/BleNotifyWriteBasic
#include "RAMstream.h"
#include "BLEstream.h"
#include "BLEstreamEsp32.h"

// プレースホルダ UUID (要生成し直し)
static const char *kServiceUuid =
    "00000000-0000-0000-0000-000000000001";
static const char *kTxUuid = "00000000-0000-0000-0000-000000000002";
static const char *kRxUuid = "00000000-0000-0000-0000-000000000003";

static blestream::Esp32Stack stack(kServiceUuid, kTxUuid, kRxUuid);
static blestream::Peripheral<blestream::Esp32Stack, 128, 128> ble(stack);

static uint32_t last_send_ms = 0;
static uint8_t counter = 0;
static blestream::ConnState last_state = blestream::ConnState::Idle;

void setup() {
    Serial.begin(115200);
    ble.begin("BLEstream", millis());
}

void loop() {
    const uint32_t now = millis();
    ble.poll(now);

    if (ble.connection_state() != last_state) {
        last_state = ble.connection_state();
        Serial.print("conn state: ");
        Serial.println(static_cast<int>(last_state));
    }

    if (ble.connected() && now - last_send_ms >= 1000) {
        last_send_ms = now;
        ble << counter++;
        ble.flush();  // 1 flush = 1 Notify
        if (!ble) {
            Serial.print("tx fail, error=");
            Serial.println(static_cast<int>(ble.last_error()));
            ble.clear();
        }
    }

    while (ble.rx_available() > 0) {
        uint8_t v = 0;
        ble >> v;
        Serial.print("rx: ");
        Serial.println(v);
    }
    if (!ble) {
        Serial.print("stream fail, error=");
        Serial.println(static_cast<int>(ble.last_error()));
        ble.clear();
    }
}
