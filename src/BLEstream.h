// BLEstream.h - BLE Peripheral Notify/Write ストリーム (Version 0.1.0)
// BLE Peripheral (広告してスマホ/PC から接続される側) の
// GATT Notify (送信) / Write (受信) 1ペアをストリーム風 (<< / >>)
// に扱うコア。C++11 ヘッダオンリー。コアは Arduino / 特定 BLE
// スタック非依存。Central 側は将来検討 (README 参照)。
// 6原則: Low RAM / Low CPU / High Speed / High Quality /
//        Low Storage / Very Useful
//
// 位置付け: ドメイン層。接続の状態遷移と
// 送受信バッファ管理が本層の責務で、無線スタック駆動は輸送概念
// (Stack 型、例: BLEstreamEsp32.h のアダプタ、ホストではモック)
// が担う。仮想関数は使わずテンプレートによる静的ディスパッチのみ。
// 送受信は RAMstream の固定長リングバッファを中継にする
// (容量はテンプレート引数 = コンパイル時定数)。
//
// 使い方:
//   #include "RAMstream.h"   // 同梱 (src/RAMstream.h)
//   #include "BLEstream.h"
//   #include "BLEstreamEsp32.h"  // ESP32 の場合 (opt-in)
//
//   blestream::Esp32Stack stack(kServiceUuid, kTxUuid, kRxUuid);
//   blestream::Peripheral<blestream::Esp32Stack, 128, 128> ble(stack);
//   ble.begin("BLEstream", millis());  // 広告開始 (待たない)
//   // loop() の中で:
//   ble.poll(millis());       // 状態遷移・受信・自動 flush を進める
//   ble << (uint8_t)0x41;     // 送信バッファへ (未接続でも保持)
//   ble.flush();              // 1 flush = 1 Notify (MTU 超は分割)
//   uint8_t v = 0;
//   if (ble.rx_available() > 0) ble >> v;
//
// 設計の要点:
// - ノンブロッキング: 時刻は poll(now_ms) / begin(..., now_ms) で
//   呼び出し側が注入する。millis() に直接依存しないためホストで
//   疑似時刻検証ができる。経過時間は uint32_t の符号なし差分で
//   計算し、millis() のラップアラウンド (約49.7日) に耐える。
// - ポーリング型: 実スタックのコールバック (接続/切断/Write受信)
//   はアダプタ側でフラグと固定長キューに変換し、コアは poll() で
//   照会するだけにする。コールバック文脈でストリーム状態を触ら
//   ないため、ホスト検証と実機の意味論が一致する。
// - 接続状態 (ConnState) とストリーム状態 (good/fail/eof) は別物。
//   切断されてもストリーム状態は自動では fail にならず、
//   ストリームが fail でも接続管理 (poll) は進む。混同しないこと。
// - 自動再広告: Connected 中に切断を poll() で検出したら、自動で
//   Advertising へ戻り広告を再開する (スマホ側の再接続を待つ)。
//   広告再開に失敗したら Advertising のまま次の poll() で再試行
//   する。stop() で明示的に Idle へ戻すまで広告を続ける。
// - 未接続時の送信意味論 (WiFistream と統一): << は送信バッファに
//   保持する (捨てない)。flush() は未接続なら false + fail
//   (Error::NotConnected) を返し、バッファは保持したままにする。
//   接続後に clear() して flush() すれば保持分がそのまま送れる。
// - MTU 意味論: 1 flush = 1 Notify が基本。送信量が
//   min(MTU-3, Config::max_notify_payload) を超える場合は、その
//   サイズ以下に分割して複数 Notify で送る (fail にはしない)。
//   MTU はスタック照会 (0 = 不明なら既定 23、ペイロード 20)。
//   max_notify_payload は一時バッファを有界にするための上限で、
//   MTU が大きくても1 Notify はこのサイズまで (小さい Notify は
//   仕様上問題ない)。境界は保持しないバイトストリームとして
//   扱う (フレーミングはアプリ側)。
// - 送信頻度制限: Notify 間隔は Config::min_tx_interval_ms 以上
//   空ける (poll 注入時刻で判定)。間隔未満では送らず、flush() は
//   false を返すが fail にはしない (Error::RateLimited で区別)。
//   1回の poll() / flush() で送る Notify 数は
//   Config::max_notify_per_poll 以下に有界化し、制御ループを
//   長時間止めない。残りは次回 poll() で続きを送る。
// - Notify 失敗時は送信チャンクを pending として保持し、clear()
//   後の再 flush() で同じチャンクから再送する (黙って失わない)。
// - 受信 (Write) はバイトストリーム。1回の poll() で取り込むのは
//   Config::max_rx_bytes_per_poll バイトまで。受信バッファに
//   収まらない分は読み捨てて fail (BufferFull) で欠落を明示する。
// - 状態語彙は RAMstream / WiFistream 等と統一: good / fail / eof、
//   失敗は sticky、clear() は状態のみリセット (バッファ内容と
//   接続状態は変えない)。
#ifndef BLESTREAM_H
#define BLESTREAM_H

// AVR の avr-gcc には C++ 標準ヘッダが無いため C ヘッダを使う
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "RAMstream.h"

#define BLESTREAM_VERSION "0.1.0"

namespace blestream {

// 状態ビット (RAMstream / WiFistream と共通の語彙)
enum StateBits {
    goodbit = 0,
    eofbit  = 1 << 0,  // 空の受信バッファからの読み出し
    failbit = 1 << 1   // 操作失敗 (未接続 flush、バッファ満杯 等)
};

// 接続状態。ストリーム状態 (good/fail) とは独立に遷移する。
enum class ConnState : uint8_t {
    Idle,         // 未開始 / stop() 後
    Advertising,  // 広告中。Central の接続待ち
    Connected     // 接続済み、Notify/Write 送受信可能
};

// 失敗の内訳。接続系とストリーム系を区別できることが要点。
enum class Error : uint8_t {
    None,
    NotConnected,  // 未接続で flush() した (バッファは保持)
    NotConfigured, // begin() に NULL 名を渡した等
    Transport,     // 広告開始 / Notify のスタックエラー
    BufferFull,    // 送受信バッファ満杯で保持できなかった
    RateLimited    // 送信間隔制限で送らなかった (fail ではない)
};

// 送信管理の設定。コンパイル時定数として型で差し替える
// (実行時設定構造体を持たない = Low RAM)。
struct DefaultConfig {
    // Notify の最小送信間隔。接続インターバルより短くしても
    // スタック側で溜まるだけなので、既定は控えめに 10ms。
    static const uint32_t min_tx_interval_ms  = 10;
    // 1回の poll() / flush() で送る Notify 数の上限 (仕事の有界化)
    static const uint8_t  max_notify_per_poll = 4;
    // 1 Notify のペイロード上限。一時/pending バッファのサイズに
    // なる。既定 MTU (23) のペイロード 20 を収めつつ RAM を抑える。
    static const uint16_t max_notify_payload  = 32;
    // 1回の poll() で受信バッファへ取り込む上限バイト数
    static const uint16_t max_rx_bytes_per_poll = 64;
};

// 輸送概念 (Stack): 以下のメソッド集合を持つ小さな型。
//   bool start_advertising(const char *device_name);
//       // 広告開始のみ。完了を待たない。冪等であること
//       // (広告中に呼ばれても壊れない)。失敗で false。
//   void stop_advertising();
//   void disconnect();
//       // 接続中なら切断する。未接続では何もしない。
//   bool is_connected();
//       // コールバックで立てたフラグの照会でよい。
//   uint16_t mtu();
//       // 交渉済み ATT MTU。不明なら 0 (コアが既定 23 とみなす)。
//   bool notify(const uint8_t *data, size_t len);
//       // Notify 1件送信。len は MTU-3 以下が保証される。
//       // 受け付けたら true。未接続・Notify 未購読 (CCCD 無効)・
//       // スタックエラーで false (チャンクは pending 保持)。
//   size_t read_received(uint8_t *buf, size_t cap);
//       // Write で受信済みのバイト列を最大 cap バイト取り出す。
//       // 無ければ 0。アダプタ側キューからの取り出しでよい。
// 状態 (ConnState / good/fail) はスタックではなく Peripheral 側が
// 持つ。スタックは事実の報告と操作だけを行う。
//
// Peripheral: BLE Peripheral 1つ + Notify/Write 送受信1ペア。
// スタックの寿命はユーザーが握る (参照保持のみ)。
template <typename Stack, size_t TxCapacity, size_t RxCapacity,
          typename Config = DefaultConfig>
class Peripheral {
    static_assert(Config::max_notify_per_poll > 0,
                  "BLEstream: max_notify_per_poll must be at least 1");
    static_assert(Config::max_notify_payload > 0 &&
                      Config::max_notify_payload <= 512,
                  "BLEstream: max_notify_payload must be 1..512");
    static_assert(Config::max_rx_bytes_per_poll > 0,
                  "BLEstream: max_rx_bytes_per_poll must be at least 1");

public:
    explicit Peripheral(Stack &stack)
        : stack_(stack),
          conn_(ConnState::Idle),
          state_(goodbit),
          last_error_(Error::None),
          device_name_(NULL),
          advertising_active_(false),
          pending_len_(0),
          has_sent_(false),
          last_tx_ms_(0),
          now_ms_(0) {}

    // ---- 接続管理 ----
    // 広告開始。待たずに Advertising へ遷移する。
    // device_name はコピーしないので長生きする文字列を渡すこと。
    // 既に Advertising/Connected なら何もせず true (冪等)。
    // 広告開始に失敗したら Idle のまま false (Error::Transport。
    // ストリーム状態は触らないので begin() を再試行できる)。
    bool begin(const char *device_name, uint32_t now_ms) {
        now_ms_ = now_ms;
        if (conn_ != ConnState::Idle) return true;
        if (device_name == NULL) {
            set_fail(Error::NotConfigured);
            return false;
        }
        device_name_ = device_name;
        if (!stack_.start_advertising(device_name_)) {
            last_error_ = Error::Transport;
            return false;
        }
        advertising_active_ = true;
        conn_ = ConnState::Advertising;
        last_error_ = Error::None;
        return true;
    }

    // 明示的に広告・接続を止めて Idle へ。バッファ内容と
    // ストリーム状態は変えない (保持分を送り直すか discard()
    // するかは利用側が決める)。
    void stop() {
        if (conn_ == ConnState::Connected) stack_.disconnect();
        if (advertising_active_) stack_.stop_advertising();
        advertising_active_ = false;
        conn_ = ConnState::Idle;
    }

    // 状態遷移・受信・自動 flush を進める。毎ループ呼ぶ前提で、
    // 1回の呼び出しでやる仕事は有界 (受信は上限バイト数まで、
    // 送信は上限 Notify 数まで)。戻り値は遷移後の接続状態。
    ConnState poll(uint32_t now_ms) {
        now_ms_ = now_ms;
        switch (conn_) {
        case ConnState::Idle:
            break;
        case ConnState::Advertising:
            if (stack_.is_connected()) {
                conn_ = ConnState::Connected;
                advertising_active_ = false;  // 接続で広告は止まる前提
                last_error_ = Error::None;
                receive_some();
                auto_flush();
            } else if (!advertising_active_) {
                // 切断後の自動再広告が前回失敗していたら再試行する
                if (stack_.start_advertising(device_name_)) {
                    advertising_active_ = true;
                    last_error_ = Error::None;
                } else {
                    last_error_ = Error::Transport;
                }
            }
            break;
        case ConnState::Connected:
            if (!stack_.is_connected()) {
                // 切断検出。自動で再広告して次の接続を待つ。
                // ストリーム状態とバッファは触らない (保持分は
                // 再接続後に送れる)。
                conn_ = ConnState::Advertising;
                if (stack_.start_advertising(device_name_)) {
                    advertising_active_ = true;
                } else {
                    advertising_active_ = false;
                    last_error_ = Error::Transport;
                }
            } else {
                receive_some();
                auto_flush();
            }
            break;
        }
        return conn_;
    }

    ConnState connection_state() const { return conn_; }
    bool connected() const { return conn_ == ConnState::Connected; }
    Error last_error() const { return last_error_; }
    // 現在の1 Notify ペイロード上限 (MTU 照会込み)。
    size_t notify_payload_limit() {
        const uint16_t mtu = stack_.mtu();
        size_t payload = (mtu == 0) ? 20u
                                    : (mtu > 3 ? (size_t)(mtu - 3) : 1u);
        if (payload > Config::max_notify_payload)
            payload = Config::max_notify_payload;
        return payload;
    }

    // ---- ストリーム状態 (接続状態とは独立) ----
    uint8_t state() const { return state_; }
    bool good() const { return state_ == goodbit; }
    bool eof() const { return (state_ & eofbit) != 0; }
    bool fail() const { return (state_ & failbit) != 0; }
    explicit operator bool() const { return good(); }
    bool operator!() const { return !good(); }

    // clear(): ストリーム状態のみリセット。バッファ内容・接続状態は
    // 変えない (std::ios::clear / RAMstream と同じ意味)。
    void clear() {
        state_ = goodbit;
        tx_.clear();
        rx_.clear();
    }
    // discard(): 送受信バッファと pending を捨て、状態も戻す。
    // 接続状態は変えない。
    void discard() {
        tx_.discard();
        rx_.discard();
        pending_len_ = 0;
        state_ = goodbit;
    }

    // ---- 送信 ----
    // 送信バッファへ1バイト。未接続でも保持する (捨てない)。
    // 満杯なら fail (Error::BufferFull)。fail 中は何もしない。
    Peripheral &operator<<(uint8_t value) {
        if (!good()) return *this;
        if (!tx_.push(value)) set_fail(Error::BufferFull);
        return *this;
    }
    // バルク書き込み。保持できたバイト数を返す。部分保持なら fail。
    size_t write(const uint8_t *src, size_t n) {
        if (!good()) return 0;
        const size_t done = tx_.write(src, n);
        if (done < n) set_fail(Error::BufferFull);
        return done;
    }
    // pending (Notify 失敗で保持中のチャンク) 込みの未送信量
    size_t tx_size() const { return tx_.size() + pending_len_; }
    size_t tx_available_to_write() const {
        return tx_.available_to_write();
    }

    // 送信バッファを Notify で送る。時刻は直近の begin()/poll()
    // の注入時刻を使う (loop では poll() の後に呼ぶ前提)。
    // flush(now_ms) は時刻を明示する版。
    // - 空なら何もせず true。
    // - 未接続なら false + fail (NotConnected)。バッファは保持。
    // - 送信間隔制限に掛かる分は送らず false (fail ではない。
    //   Error::RateLimited)。残りは次回 poll()/flush() で送る。
    // - 1回の呼び出しで送るのは max_notify_per_poll 件まで。
    //   残りがあれば false (fail ではない)。
    // - Notify 失敗なら false + fail (Transport)。失敗チャンクは
    //   pending 保持し、clear() 後の再 flush() で再送する。
    // 全量送れたら true。fail 中は送らない (sticky)。
    bool flush() { return flush_at(now_ms_); }
    bool flush(uint32_t now_ms) {
        now_ms_ = now_ms;
        return flush_at(now_ms);
    }

    // ---- 受信 ----
    // 受信バッファから1バイト。空なら eof|fail で out は不変。
    Peripheral &operator>>(uint8_t &out) {
        if (!good()) return *this;
        if (!rx_.pop(out)) {
            state_ = static_cast<uint8_t>(state_ | eofbit | failbit);
        }
        return *this;
    }
    // バルク読み出し。読めたバイト数を返す。不足なら eof|fail。
    size_t read(uint8_t *dst, size_t n) {
        if (!good()) return 0;
        const size_t done = rx_.read(dst, n);
        if (done < n)
            state_ = static_cast<uint8_t>(state_ | eofbit | failbit);
        return done;
    }
    size_t rx_available() const { return rx_.available(); }

private:
    void set_fail(Error error) {
        state_ = static_cast<uint8_t>(state_ | failbit);
        last_error_ = error;
    }

    // 送信間隔制限を満たしているか。符号なし差分で
    // ラップアラウンドに耐える。
    bool rate_ok(uint32_t now_ms) const {
        if (!has_sent_) return true;
        return static_cast<uint32_t>(now_ms - last_tx_ms_) >=
               Config::min_tx_interval_ms;
    }

    void auto_flush() {
        if (good() && tx_size() > 0) flush_at(now_ms_);
    }

    bool flush_at(uint32_t now_ms) {
        if (!good()) return false;
        if (tx_size() == 0) return true;
        if (!connected()) {
            set_fail(Error::NotConnected);
            return false;
        }
        uint8_t sent = 0;
        while (tx_size() > 0) {
            if (sent >= Config::max_notify_per_poll) {
                // 仕事の有界化。残りは次回。fail ではない。
                last_error_ = Error::RateLimited;
                return false;
            }
            if (!rate_ok(now_ms)) {
                last_error_ = Error::RateLimited;
                return false;
            }
            if (pending_len_ == 0) {
                size_t n = tx_.size();
                const size_t limit = notify_payload_limit();
                if (n > limit) n = limit;
                tx_.read(pending_, n);
                tx_.clear();  // read 成功分のみ。状態は一元管理
                pending_len_ = static_cast<uint16_t>(n);
            }
            if (!stack_.notify(pending_, pending_len_)) {
                // pending を保持したまま fail。clear() 後に再送可能。
                set_fail(Error::Transport);
                return false;
            }
            pending_len_ = 0;
            has_sent_ = true;
            last_tx_ms_ = now_ms;
            ++sent;
        }
        last_error_ = Error::None;
        return true;
    }

    // Write 受信分を小チャンクでリングバッファへ移す
    // (上限バイト数まで = 仕事の有界化)。
    // バッファに収まらない分は読み捨てて fail で欠落を明示する。
    void receive_some() {
        size_t budget = Config::max_rx_bytes_per_poll;
        bool overflow = false;
        uint8_t chunk[32];
        while (budget > 0) {
            size_t want = budget;
            if (want > sizeof(chunk)) want = sizeof(chunk);
            const size_t got = stack_.read_received(chunk, want);
            if (got == 0) break;
            budget -= got;
            if (!overflow) {
                const size_t done = rx_.write(chunk, got);
                if (done < got) {
                    rx_.clear();  // 状態は Peripheral 側で一元管理
                    overflow = true;
                }
            }
        }
        if (overflow) set_fail(Error::BufferFull);
    }

    Stack &stack_;
    ramstream::RingBuffer<TxCapacity> tx_;
    ramstream::RingBuffer<RxCapacity> rx_;
    uint8_t pending_[Config::max_notify_payload];
    ConnState conn_;
    uint8_t state_;
    Error last_error_;
    const char *device_name_;  // コピーしない (長生きする文字列前提)
    bool advertising_active_;
    uint16_t pending_len_;
    bool has_sent_;
    uint32_t last_tx_ms_;
    uint32_t now_ms_;  // 直近の begin()/poll()/flush(now) 注入時刻
};

} // namespace blestream

#endif // BLESTREAM_H
