// BLEstreamEsp32.h のホスト構文確認 (検証層①の補助)
// 実 ESP32 コアではない。モックヘッダに対してアダプタと
// 利用コードがコンパイル・実行できることだけを確認する。
// BLESTREAM_MOCK_CORE=3: core 3.3.13 旧 API 形 (BLEDevice/BLE2902)
// BLESTREAM_MOCK_CORE=4: core 4.0.0 新 API 形 (<BLE.h>)
// ビルド: bash tests/run_host_tests.sh (両方を回す)
#include <stdio.h>
#include <string.h>

#include "RAMstream.h"
#include "BLEstream.h"
#include "BLEstreamEsp32.h"

static int checks = 0;
static int failures = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        ++checks;                                                       \
        if (!(cond)) {                                                  \
            ++failures;                                                 \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                               \
    } while (0)

int main() {
    blestream::Esp32Stack stack("00000000-0000-0000-0000-000000000001",
                                "00000000-0000-0000-0000-000000000002",
                                "00000000-0000-0000-0000-000000000003");
    blestream::Peripheral<blestream::Esp32Stack, 128, 128> ble(stack);
    CHECK(ble.begin("BLEstream", 0));
    CHECK(ble.connection_state() == blestream::ConnState::Advertising);

#if BLESTREAM_ESP32_CORE4
    // コールバック相当: 接続 (MTU 247) と Write 受信を直接起こす
    stack.server.simulate_connect(247);
    ble.poll(10);
    CHECK(ble.connected());
    CHECK(stack.mtu() == 247);
    stack.server.simulate_mtu(100);
    CHECK(stack.mtu() == 100);
    stack.rx_char.simulate_write("hi", 2);
    ble.poll(20);
    CHECK(ble.rx_available() == 2);
    uint8_t v = 0;
    ble >> v;
    CHECK(v == 'h');
    // 未購読では notify されず pending 保持 + fail
    stack.tx_char.set_subscribed(0);
    ble << (uint8_t)0x41;
    CHECK(!ble.flush(30));
    CHECK(ble.fail());
    CHECK(stack.tx_char.notify_count() == 0);
    // 購読後に clear + flush で保持分が送れる
    stack.tx_char.set_subscribed(1);
    ble.clear();
    CHECK(ble.flush(50));
    CHECK(stack.tx_char.notify_count() == 1);
    stack.server.simulate_disconnect();
    ble.poll(60);
    CHECK(ble.connection_state() == blestream::ConnState::Advertising);
    CHECK(stack.mtu() == 0);
#else
    // コールバック相当: 接続フラグと Write 受信を直接起こす
    stack.server_callbacks.onConnect(NULL);
    ble.poll(10);
    CHECK(ble.connected());
    CHECK(stack.mtu() == 0);  // 旧コアは不明 (既定 23 前提)
    stack.rx_char->setValue((uint8_t *)"hi", 2);
    stack.rx_callbacks.onWrite(stack.rx_char);
    ble.poll(20);
    CHECK(ble.rx_available() == 2);
    uint8_t v = 0;
    ble >> v;
    CHECK(v == 'h');
    // 未購読 (CCCD 無効) では notify されず pending 保持 + fail
    stack.tx_cccd->setNotifications(false);
    ble << (uint8_t)0x41;
    CHECK(!ble.flush(30));
    CHECK(ble.fail());
    CHECK(stack.tx_char->notify_count == 0);
    // 購読後に clear + flush で保持分が送れる
    stack.tx_cccd->setNotifications(true);
    ble.clear();
    CHECK(ble.flush(50));
    CHECK(stack.tx_char->notify_count == 1);
    stack.server_callbacks.onDisconnect(NULL);
    ble.poll(60);
    CHECK(ble.connection_state() == blestream::ConnState::Advertising);
#endif
    ble.stop();
    printf("adapter syntax test ok (mock core %d.x, %d checks)\n",
           BLESTREAM_ESP32_CORE4 ? 4 : 3, checks);
    return failures == 0 ? 0 : 1;
}
