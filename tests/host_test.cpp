// BLEstream ホストテスト (検証層①: モックスタック + 疑似時刻)
// ビルド: bash tests/run_host_tests.sh (リポジトリルートから)
#include <stdio.h>
#include <string.h>

#include "BLEstream.h"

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

using blestream::ConnState;
using blestream::Error;

// 間隔制限なし・分割を一気に送れる設定
struct FastConfig {
    static const uint32_t min_tx_interval_ms    = 0;
    static const uint8_t  max_notify_per_poll   = 8;
    static const uint16_t max_notify_payload    = 32;
    static const uint16_t max_rx_bytes_per_poll = 64;
};
// 間隔制限あり (10ms)
struct RateConfig {
    static const uint32_t min_tx_interval_ms    = 10;
    static const uint8_t  max_notify_per_poll   = 8;
    static const uint16_t max_notify_payload    = 32;
    static const uint16_t max_rx_bytes_per_poll = 64;
};
// 1 poll 1 Notify まで (有界化の確認)
struct BoundedConfig {
    static const uint32_t min_tx_interval_ms    = 0;
    static const uint8_t  max_notify_per_poll   = 1;
    static const uint16_t max_notify_payload    = 32;
    static const uint16_t max_rx_bytes_per_poll = 64;
};

// モックスタック: 接続状態はテストが手で動かす。Notify は
// パケット単位で記録し、Write 受信はキューに積んだ分を返す。
struct MockStack {
    bool connected_flag;
    bool fail_advertising;
    bool fail_notify;
    uint16_t mtu_value;
    int advertise_calls;
    int stop_advertise_calls;
    int disconnect_calls;
    const char *last_name;

    struct Packet {
        uint8_t data[512];
        size_t len;
    };
    Packet sent[32];
    int sent_count;

    uint8_t rx_queue[512];
    size_t rx_len;
    size_t rx_pos;

    MockStack()
        : connected_flag(false), fail_advertising(false),
          fail_notify(false), mtu_value(0), advertise_calls(0),
          stop_advertise_calls(0), disconnect_calls(0),
          last_name(NULL), sent_count(0), rx_len(0), rx_pos(0) {}

    bool start_advertising(const char *name) {
        ++advertise_calls;
        last_name = name;
        return !fail_advertising;
    }
    void stop_advertising() { ++stop_advertise_calls; }
    void disconnect() {
        ++disconnect_calls;
        connected_flag = false;
    }
    bool is_connected() { return connected_flag; }
    uint16_t mtu() { return mtu_value; }
    bool notify(const uint8_t *data, size_t len) {
        if (fail_notify || !connected_flag) return false;
        memcpy(sent[sent_count].data, data, len);
        sent[sent_count].len = len;
        ++sent_count;
        return true;
    }
    size_t read_received(uint8_t *buf, size_t cap) {
        size_t avail = rx_len - rx_pos;
        if (avail > cap) avail = cap;
        memcpy(buf, rx_queue + rx_pos, avail);
        rx_pos += avail;
        if (rx_pos == rx_len) { rx_pos = 0; rx_len = 0; }
        return avail;
    }
    // テスト補助: Central からの Write を積む
    void inject_write(const uint8_t *data, size_t len) {
        memcpy(rx_queue + rx_len, data, len);
        rx_len += len;
    }
};

typedef blestream::Peripheral<MockStack, 128, 128, FastConfig> BleFast;

// 広告開始→接続→切断→再広告、stop、冪等 begin
static void test_state_transitions() {
    MockStack mock;
    BleFast ble(mock);
    CHECK(ble.connection_state() == ConnState::Idle);
    CHECK(ble.begin("BLEstream", 0));
    CHECK(ble.connection_state() == ConnState::Advertising);
    CHECK(mock.advertise_calls == 1);
    CHECK(strcmp(mock.last_name, "BLEstream") == 0);
    CHECK(ble.begin("BLEstream", 10));  // 冪等
    CHECK(mock.advertise_calls == 1);
    CHECK(ble.poll(20) == ConnState::Advertising);

    mock.connected_flag = true;  // Central が接続
    CHECK(ble.poll(30) == ConnState::Connected);
    CHECK(ble.connected());

    mock.connected_flag = false;  // 切断 → 自動再広告
    CHECK(ble.poll(40) == ConnState::Advertising);
    CHECK(mock.advertise_calls == 2);

    mock.connected_flag = true;  // 再接続
    CHECK(ble.poll(50) == ConnState::Connected);

    ble.stop();  // Connected から stop: disconnect + Idle
    CHECK(ble.connection_state() == ConnState::Idle);
    CHECK(mock.disconnect_calls == 1);
    CHECK(ble.poll(60) == ConnState::Idle);

    // 再開して Advertising から stop
    CHECK(ble.begin("BLEstream", 70));
    ble.stop();
    CHECK(ble.connection_state() == ConnState::Idle);
    CHECK(mock.stop_advertise_calls >= 1);
}

// 広告開始失敗と再広告失敗のリトライ、NULL 名
static void test_advertising_failure() {
    MockStack mock;
    BleFast ble(mock);
    CHECK(!ble.begin(NULL, 0));
    CHECK(ble.fail());
    CHECK(ble.last_error() == Error::NotConfigured);
    ble.clear();

    mock.fail_advertising = true;
    CHECK(!ble.begin("BLEstream", 0));
    CHECK(ble.connection_state() == ConnState::Idle);
    CHECK(ble.good());  // 接続系失敗でストリームは汚れない
    CHECK(ble.last_error() == Error::Transport);
    mock.fail_advertising = false;
    CHECK(ble.begin("BLEstream", 10));  // 再試行できる

    // 接続→切断時に再広告失敗 → Advertising のまま poll で再試行
    mock.connected_flag = true;
    CHECK(ble.poll(20) == ConnState::Connected);
    mock.connected_flag = false;
    mock.fail_advertising = true;
    CHECK(ble.poll(30) == ConnState::Advertising);
    const int calls = mock.advertise_calls;
    CHECK(ble.poll(40) == ConnState::Advertising);
    CHECK(mock.advertise_calls == calls + 1);  // 再試行している
    mock.fail_advertising = false;
    CHECK(ble.poll(50) == ConnState::Advertising);
    CHECK(mock.advertise_calls == calls + 2);
    CHECK(ble.poll(60) == ConnState::Advertising);
    CHECK(mock.advertise_calls == calls + 2);  // 成功後は再試行しない
}

// 未接続保持と接続後送信、未接続 flush は fail + 保持
static void test_unconnected_hold() {
    MockStack mock;
    BleFast ble(mock);
    ble.begin("BLEstream", 0);
    ble << (uint8_t)0x41 << (uint8_t)0x42;
    CHECK(ble.tx_size() == 2);
    CHECK(!ble.flush(10));
    CHECK(ble.fail());
    CHECK(ble.last_error() == Error::NotConnected);
    CHECK(ble.tx_size() == 2);  // 保持されている
    CHECK(mock.sent_count == 0);

    mock.connected_flag = true;
    ble.poll(20);  // fail 中は自動 flush しない
    CHECK(ble.connected());
    CHECK(mock.sent_count == 0);
    ble.clear();
    CHECK(ble.flush(30));
    CHECK(mock.sent_count == 1);
    CHECK(mock.sent[0].len == 2);
    CHECK(mock.sent[0].data[0] == 0x41 && mock.sent[0].data[1] == 0x42);
    CHECK(ble.tx_size() == 0);
    CHECK(ble.flush(40));  // 空 flush は true、Notify しない
    CHECK(mock.sent_count == 1);
}

// 1 flush = 1 Notify、poll 自動 flush
static void test_one_flush_one_notify() {
    MockStack mock;
    BleFast ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    const uint8_t msg[5] = {1, 2, 3, 4, 5};
    CHECK(ble.write(msg, 5) == 5);
    CHECK(ble.flush(20));
    CHECK(mock.sent_count == 1);
    CHECK(mock.sent[0].len == 5);
    CHECK(memcmp(mock.sent[0].data, msg, 5) == 0);

    ble << (uint8_t)0xFF;
    ble.poll(30);  // 自動 flush
    CHECK(mock.sent_count == 2);
    CHECK(mock.sent[1].len == 1 && mock.sent[1].data[0] == 0xFF);
}

// MTU 分割: 既定 MTU 23 → ペイロード20。45バイトは 20+20+5
static void test_mtu_split_default() {
    MockStack mock;  // mtu 0 = 不明 → 既定23
    BleFast ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    CHECK(ble.notify_payload_limit() == 20);
    uint8_t msg[45];
    for (int i = 0; i < 45; ++i) msg[i] = (uint8_t)i;
    CHECK(ble.write(msg, 45) == 45);
    CHECK(ble.flush(20));
    CHECK(mock.sent_count == 3);
    CHECK(mock.sent[0].len == 20);
    CHECK(mock.sent[1].len == 20);
    CHECK(mock.sent[2].len == 5);
    CHECK(mock.sent[1].data[0] == 20);
    CHECK(mock.sent[2].data[4] == 44);
    CHECK(ble.good());  // 分割は fail ではない
}

// MTU 交渉済み (247) でも max_notify_payload (32) で頭打ち
static void test_mtu_split_capped() {
    MockStack mock;
    mock.mtu_value = 247;
    BleFast ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    CHECK(ble.notify_payload_limit() == 32);
    uint8_t msg[70];
    memset(msg, 0x5A, sizeof(msg));
    CHECK(ble.write(msg, 70) == 70);
    CHECK(ble.flush(20));
    CHECK(mock.sent_count == 3);
    CHECK(mock.sent[0].len == 32);
    CHECK(mock.sent[1].len == 32);
    CHECK(mock.sent[2].len == 6);
}

// 小さい MTU (23未満の異常値でも1バイト以上は送れる)
static void test_mtu_tiny() {
    MockStack mock;
    mock.mtu_value = 3;  // 異常値。ペイロードは最低1に倒す
    BleFast ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    CHECK(ble.notify_payload_limit() == 1);
    ble << (uint8_t)1 << (uint8_t)2;
    CHECK(ble.flush(20));
    CHECK(mock.sent_count == 2);
}

// 送信頻度制限: 間隔未満では送らない・経過後送る。fail にならない
static void test_rate_limit() {
    MockStack mock;
    blestream::Peripheral<MockStack, 128, 128, RateConfig> ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    ble << (uint8_t)1;
    CHECK(ble.flush(100));  // 初回は即送れる
    CHECK(mock.sent_count == 1);
    ble << (uint8_t)2;
    CHECK(!ble.flush(105));  // 5ms < 10ms: 送らない
    CHECK(ble.good());       // fail ではない
    CHECK(ble.last_error() == Error::RateLimited);
    CHECK(mock.sent_count == 1);
    CHECK(ble.tx_size() == 1);
    ble.poll(109);  // 自動 flush も制限を受ける
    CHECK(mock.sent_count == 1);
    ble.poll(110);  // ちょうど10ms経過 → 送る
    CHECK(mock.sent_count == 2);
    CHECK(mock.sent[1].data[0] == 2);
    CHECK(ble.last_error() == Error::None);
}

// 分割送信にも間隔制限が効く (Notify ごとに間隔)
static void test_rate_limit_split() {
    MockStack mock;
    blestream::Peripheral<MockStack, 128, 128, RateConfig> ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    uint8_t msg[45];  // 20+20+5 の3 Notify になる量
    memset(msg, 0x11, sizeof(msg));
    CHECK(ble.write(msg, 45) == 45);
    CHECK(!ble.flush(100));  // 1件送って間隔制限で残る
    CHECK(mock.sent_count == 1);
    CHECK(ble.good());
    ble.poll(110);
    CHECK(mock.sent_count == 2);
    ble.poll(120);
    CHECK(mock.sent_count == 3);
    CHECK(ble.tx_size() == 0);
}

// 1 poll の仕事の有界化 (max_notify_per_poll)
static void test_bounded_per_poll() {
    MockStack mock;
    blestream::Peripheral<MockStack, 128, 128, BoundedConfig> ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    uint8_t msg[45];
    memset(msg, 0x22, sizeof(msg));
    CHECK(ble.write(msg, 45) == 45);
    ble.poll(20);  // 自動 flush は1 Notify まで
    CHECK(mock.sent_count == 1);
    CHECK(ble.good());
    ble.poll(30);
    CHECK(mock.sent_count == 2);
    CHECK(ble.flush(40));  // 残り5バイトで完了
    CHECK(mock.sent_count == 3);
}

// Write 受信がリングバッファ経由で読める
static void test_receive() {
    MockStack mock;
    BleFast ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    const uint8_t msg[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    mock.inject_write(msg, 4);
    CHECK(ble.rx_available() == 0);  // poll 前は取り込まない
    ble.poll(20);
    CHECK(ble.rx_available() == 4);
    uint8_t v = 0;
    ble >> v;
    CHECK(v == 0xDE);
    uint8_t buf[3];
    CHECK(ble.read(buf, 3) == 3);
    CHECK(memcmp(buf, msg + 1, 3) == 0);
    CHECK(ble.good());
    // 空読みは eof|fail、出力不変
    v = 0x77;
    ble >> v;
    CHECK(v == 0x77);
    CHECK(ble.eof() && ble.fail());
    ble.clear();
    CHECK(ble.good());
}

// 送信満杯 fail、受信溢れは読み捨て + fail で欠落明示
static void test_buffer_full() {
    MockStack mock;
    blestream::Peripheral<MockStack, 8, 8, FastConfig> ble(mock);
    ble.begin("BLEstream", 0);
    for (int i = 0; i < 8; ++i) ble << (uint8_t)i;
    CHECK(ble.good());
    ble << (uint8_t)0xFF;  // 満杯
    CHECK(ble.fail());
    CHECK(ble.last_error() == Error::BufferFull);
    CHECK(ble.tx_size() == 8);
    ble.discard();
    CHECK(ble.good() && ble.tx_size() == 0);

    mock.connected_flag = true;
    ble.poll(10);
    uint8_t big[20];
    memset(big, 0x33, sizeof(big));
    mock.inject_write(big, 20);  // Rx 容量8を超える
    ble.poll(20);
    CHECK(ble.rx_available() == 8);  // 収まる分は残る
    CHECK(ble.fail());               // 欠落を明示
    CHECK(ble.last_error() == Error::BufferFull);
    ble.clear();
    uint8_t buf[8];
    CHECK(ble.read(buf, 8) == 8);
}

// 時刻ラップアラウンド (送信間隔判定)
static void test_time_wraparound() {
    MockStack mock;
    blestream::Peripheral<MockStack, 128, 128, RateConfig> ble(mock);
    const uint32_t t0 = 0xFFFFFFF0u;
    ble.begin("BLEstream", t0);
    mock.connected_flag = true;
    ble.poll(t0);
    ble << (uint8_t)1;
    CHECK(ble.flush(t0 + 5));
    CHECK(mock.sent_count == 1);
    ble << (uint8_t)2;
    CHECK(!ble.flush(t0 + 10));   // 5ms 経過、ラップ前
    CHECK(mock.sent_count == 1);
    ble.poll(t0 + 15);            // ラップを跨いで10ms経過
    CHECK(mock.sent_count == 2);
}

// Notify 失敗: fail + pending 保持、clear 後同じチャンクを再送
static void test_notify_failure() {
    MockStack mock;
    BleFast ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    const uint8_t msg[3] = {9, 8, 7};
    CHECK(ble.write(msg, 3) == 3);
    mock.fail_notify = true;
    CHECK(!ble.flush(20));
    CHECK(ble.fail());
    CHECK(ble.last_error() == Error::Transport);
    CHECK(ble.tx_size() == 3);  // pending 保持で失わない
    CHECK(mock.sent_count == 0);
    // fail 中は再送しない (sticky)
    mock.fail_notify = false;
    CHECK(!ble.flush(30));
    CHECK(mock.sent_count == 0);
    ble.clear();
    CHECK(ble.flush(40));  // 同じチャンクを再送
    CHECK(mock.sent_count == 1);
    CHECK(mock.sent[0].len == 3);
    CHECK(memcmp(mock.sent[0].data, msg, 3) == 0);
    CHECK(ble.tx_size() == 0);
}

// 切断してもストリーム状態・バッファは不変、再接続後に送れる
static void test_disconnect_keeps_stream() {
    MockStack mock;
    BleFast ble(mock);
    ble.begin("BLEstream", 0);
    mock.connected_flag = true;
    ble.poll(10);
    ble << (uint8_t)0x55;
    mock.connected_flag = false;
    ble.poll(20);  // 切断検出 → 再広告
    CHECK(ble.connection_state() == ConnState::Advertising);
    CHECK(ble.good());           // ストリームは fail にならない
    CHECK(ble.tx_size() == 1);   // 保持分も残る
    mock.connected_flag = true;
    ble.poll(30);  // 再接続で自動 flush
    CHECK(ble.connected());
    CHECK(mock.sent_count == 1);
    CHECK(mock.sent[0].data[0] == 0x55);
}

static void test_version() {
    CHECK(strcmp(BLESTREAM_VERSION, "0.1.0") == 0);
    CHECK(strcmp(RAMSTREAM_VERSION, "0.1.0") == 0);
}

int main() {
    test_version();
    test_state_transitions();
    test_advertising_failure();
    test_unconnected_hold();
    test_one_flush_one_notify();
    test_mtu_split_default();
    test_mtu_split_capped();
    test_mtu_tiny();
    test_rate_limit();
    test_rate_limit_split();
    test_bounded_per_poll();
    test_receive();
    test_buffer_full();
    test_time_wraparound();
    test_notify_failure();
    test_disconnect_keeps_stream();
    printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
