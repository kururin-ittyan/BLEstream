# BLEstream

[English](README.en.md)

Version **0.1.0**

> **実機未検証**: ESP32 実機での広告・接続・Notify/Write は
> 未実施です。ホストテストと実コンパイル（Nano / ESP32 core
> 4.0.0）までが検証範囲で、core 3.3.13 の実コンパイルは CI で
> 確認します。実 Central との通信は未保証です。
> 「検証状況」節を必ず読んでください。

BLE Peripheral（広告してスマホ/PC から接続される側）の GATT
Notify（送信）/ Write（受信）1ペアをストリーム風（`<<` / `>>`）
に扱う Arduino 向け C++11 ヘッダオンリーライブラリ。接続の
状態遷移コアは Arduino 非依存でモック検証でき、ESP32 スタックは
薄いアダプタ（opt-in）に閉じ込める。仮想関数なし、送受信は
RAMstream（依存ライブラリ） 固定長リングバッファを中継にする。
Central 側は将来検討。

## 構成

| ファイル | 役割 |
| :--- | :--- |
| `src/BLEstream.h` | コア。接続状態遷移、自動再広告、MTU 分割、送信頻度制限、送受信バッファ、状態語彙。Arduino 非依存（時刻は呼び出し側注入） |
| `src/BLEstreamEsp32.h` | ESP32 アダプタ（opt-in）。core 4.0.0 新 BLE API と core 3.3.13 旧 BLE API の両対応。ESP32 以外で include すると `#error` |
| RAMstream（依存） | 固定長リングバッファ（Library Manager 依存） |
| `examples/BleNotifyWriteBasic/` | ESP32 向け最小スケッチ（UUID はプレースホルダ） |
| `examples/BleCoreMockNano/` | Nano + モックスタック。コアの実コンパイル確認用 |
| `tests/host_test.cpp` | モックスタック＋疑似時刻のホストテスト |
| `tests/mock_esp32/` | ESP32 アダプタのホスト構文確認用モック（core 3.x / 4.x 両形。実コアではない） |

## API

```cpp
#include "RAMstream.h"
#include "BLEstream.h"
#include "BLEstreamEsp32.h"

static blestream::Esp32Stack stack(kServiceUuid, kTxUuid, kRxUuid);
static blestream::Peripheral<blestream::Esp32Stack, 128, 128> ble(stack);
// テンプレート引数: <Stack, TxCapacity, RxCapacity, Config=DefaultConfig>

ble.begin("BLEstream", millis());  // 広告開始。待たない

// loop() の中で毎回:
ble.poll(millis());          // 状態遷移・受信・自動 flush
ble << (uint8_t)0x41;        // 送信バッファへ (未接続でも保持)
ble.flush();                 // 1 flush = 1 Notify (MTU 超は分割)
uint8_t v = 0;
if (ble.rx_available() > 0) ble >> v;
if (!ble) { /* ble.last_error() で内訳 */ ble.clear(); }
```

設定は型で差し替える（実行時設定構造体を持たない）:

```cpp
struct MyConfig {
    static const uint32_t min_tx_interval_ms    = 10;  // Notify 最小間隔
    static const uint8_t  max_notify_per_poll   = 4;   // 1 poll の上限
    static const uint16_t max_notify_payload    = 32;  // 1 Notify 上限
    static const uint16_t max_rx_bytes_per_poll = 64;  // 受信取り込み上限
};
```

既定値（`DefaultConfig`）は上記と同じ。

## GATT 構成と ESP32 core 対応

| 要素 | 方向 | 備考 |
| :--- | :--- | :--- |
| Service | — | UUID は利用側が生成してアダプタへ渡す |
| TX Characteristic | Peripheral → Central（Notify） | Notify のみ（Read なし）。Central 側で Notify 有効化（CCCD）が必要 |
| RX Characteristic | Central → Peripheral（Write） | Write / Write Without Response 両対応、暗号化なし |

ESP32 Arduino core の BLE API は 4.0.0 で再構成され、旧
`BLEDevice` / `BLE2902.h` が削除された。アダプタは
`ESP_ARDUINO_VERSION` で分岐し、両方に対応する:

- **core 4.0.0 以降**: 新 API（`<BLE.h>`、`BLE.begin()` /
  `BLE.createServer()`、ハンドル型、`BLEProperty` /
  `BLEPermission`）。Notify 特性の CCCD (0x2902) はスタックが
  **自動生成**するため、手動で付ける必要はない（付ける API
  自体が無い）。交渉済み MTU は接続/MTU 変更コールバックから
  取得する。
- **core 3.3.13 以前**: 旧 API（`<BLEDevice.h>` 等、ポインタ型、
  `PROPERTY_*` 定数）。CCCD は `BLE2902` を明示的に付ける
  （従来どおり）。MTU 照会は未実装で常に不明（既定 23 前提、
  ペイロード 20 バイト分割。安全側）。

**Notify 購読（CCCD）の意味論（両コアで統一、実機未検証）**:
Central が接続していても Notify を購読（CCCD 有効化）して
いなければ `notify` は失敗として扱い、送信チャンクは pending
保持されて fail（`Error::Transport`）が立つ。購読後に
`clear()` して `flush()` すれば保持分が送れる。購読前の
データを黙って捨てることはしない。
（判定は core 4.0.0: `getSubscribedCount() > 0`、
core 3.3.13: `BLE2902::getNotifications()`）

UUID は文字列ポインタ保持のみ（コピーしない）。example の
プレースホルダ UUID のまま公開製品に使わないこと（uuidgen 等で
生成し直す）。

## 接続状態遷移

接続状態（`ConnState`）とストリーム状態（good/fail/eof）は**別物**
として扱う。切断されてもストリームは自動で fail にならず、
ストリームが fail でも接続管理（`poll`）は進む。

```
        begin()           Central 接続
 Idle ──────────► Advertising ──────────► Connected
  ▲                   ▲                       │
  │                   └── 切断検出で自動再広告 ┘
  └──────────── stop() はどの状態からでも Idle へ
```

- `poll(now_ms)` 駆動のノンブロッキング設計。時刻は呼び出し側が
  注入するので `millis()` に直接依存せず、ホストで疑似時刻検証が
  できる。経過時間は `uint32_t` の符号なし差分で計算し、
  `millis()` のラップアラウンド（約49.7日）に耐える。
- **自動再広告**: 切断を `poll()` で検出したら自動で
  `Advertising` へ戻り広告を再開する。広告再開に失敗したら
  `Advertising` のまま次の `poll()` で再試行する。`stop()` で
  明示的に止めるまで広告を続ける（スマホ側の再接続待ち）。
  ただし `disconnect()` / `stop()` は広告停止のみで、既存接続の
  能動切断は未実装（相手側の切断を待つ）。
- 実スタックのコールバックはアダプタ側でフラグと固定長キューに
  変換し、コアは `poll()` で照会するだけ（ポーリング型）。
  コールバック文脈でストリーム状態を触らないため、ホスト検証と
  実機の意味論が一致する。
- 広告開始失敗は `begin()` が `false`（`Error::Transport`）を
  返し `Idle` のまま。ストリーム状態は汚れないので再試行できる。
  初期化途中で失敗した場合の再試行挙動は実機未検証。

## 送受信の意味論（正直に）

- **未接続時の送信はバッファ保持。** `<<` / `write` は接続状態に
  関わらず送信バッファへ入る。`flush()` は未接続なら
  `false` + fail（`Error::NotConnected`）を返し、バッファは
  保持したまま。接続後に `clear()` して `flush()` すれば
  保持分が送れる。容量超過分は fail（`BufferFull`）で明示し、
  黙って捨てない。
- **1 flush = 1 Notify が基本。MTU 超は分割する。**
  1 Notify のペイロード上限は
  `min(MTU-3, Config::max_notify_payload)`。MTU はスタック照会
  （不明なら既定 23 → ペイロード 20 バイト）。
  `max_notify_payload`（既定 32）は一時/pending バッファを
  有界にするための上限で、MTU が大きくても1 Notify はこの
  サイズまで。パケット境界は保持しないバイトストリームとして
  扱う（フレーミングはアプリ側）。`poll()` は接続中に送信
  バッファが空でなければ自動 flush する。
- **送信頻度制限**: Notify 間隔は `min_tx_interval_ms`（既定
  10ms）以上空ける。間隔未満では送らず、`flush()` は `false` を
  返すが **fail にはしない**（`Error::RateLimited` で区別）。
  1回の `poll()` / `flush()` で送る Notify 数も
  `max_notify_per_poll`（既定 4）以下に有界化する。残りは次回
  `poll()` で続きを送る。制御ループを長時間止めないため。
- **Notify 失敗時はチャンクを pending 保持**し、fail
  （`Transport`）を立てる。未購読（CCCD 無効）もこの扱い。
  `clear()` 後の再 `flush()` で同じチャンクから再送する
  （黙って失わない）。
- **受信はバイトストリーム。** Write の境界は保持しない。
  1回の `poll()` で取り込むのは `max_rx_bytes_per_poll`
  バイトまで。受信バッファに収まらない分は読み捨てて fail
  （`BufferFull`）で欠落を明示する。
- ストリーム状態は Stream シリーズ共通: good/fail/eof、sticky、
  `clear()` は状態のみリセット（バッファ・接続は不変）、
  `discard()` はバッファと pending も捨てる。空の受信バッファ
  からの `>>` は eof|fail で出力引数は不変（先に
  `rx_available()` を見ること）。
- デバイス名・UUID はコピーしない（ポインタ保持のみ、Low RAM）。
  文字列リテラル等、オブジェクトより長生きする文字列を渡すこと。

## やらないこと（将来検討）

- Central 側（スキャン・接続する側）、複数接続、ペアリング/
  ボンディングの詳細（暗号化必須特性等）、OTA、Indicate、
  Read 特性、複数サービス/キャラクタリスティック。
- **NimBLE との比較は未実施。** ESP32 同梱 BLE スタックは
  Flash/RAM 消費が大きいことで知られ、NimBLE-Arduino の方が
  軽いとされるが、サイズ比較は実機確認時点の課題とする
  （モックや伝聞で断定しない）。コアは輸送概念で分離してある
  ので、NimBLE アダプタは1枚追加で済む想定。
- スレッド / 割り込み安全性は保証しない。特に ESP32 アダプタの
  受信キューはコールバック文脈と loop 文脈の両方から触るため、
  実機確認時に競合を検証すること。

## 検証状況（層を分けて記録）

- ①ホスト: モックスタック＋疑似時刻で **145 checks 全通過**
  （バージョン定数2件を含む。広告開始→接続→切断→再広告、
  stop、広告失敗と再試行、未接続保持と接続後送信、
  1 flush = 1 Notify と poll 自動 flush、MTU 分割（既定23で
  20+20+5、MTU 247 でも上限32で分割、異常 MTU でも最低
  1バイト）、送信頻度制限、1 poll の有界化、Write 受信、
  送受信満杯 fail、時刻ラップアラウンド、Notify 失敗時の
  pending 保持と再送、切断でストリーム不変）。
  `g++ -std=c++11 -Wall -Wextra -Werror`、ASan+UBSan も
  全通過（`bash tests/run_host_tests.sh`、sanitize は
  `BLESTREAM_SANITIZE=1`）。
- ①ホスト（アダプタ構文）: ESP32 アダプタ＋利用コードを
  `tests/mock_esp32/` のモックヘッダに対して、core 3.3.13 旧
  API 形（12 checks）と core 4.0.0 新 API 形（14 checks）の
  両方でコンパイル・実行し、構文・概念整合と未購読時の
  pending 保持を確認した（実コア確認ではない。ASan+UBSan
  でも全通過）。
- ②実コンパイル（Nano）: Arduino Nano（`arduino:avr:nano`、
  AVR コア 1.8.8）でコア＋モックスタックの
  [`examples/BleCoreMockNano/`](examples/BleCoreMockNano/) が成功。
  **Flash 3,062 B / 30,720 B、RAM 467 B / 2,048 B**
  （Serial 出力＋送受信バッファ各64B＋pending 32B込み）。
  状態遷移コアが AVR でも通ることの確認であり、BLE 通信の
  確認ではない。
- ②実コンパイル（ESP32 core 4.0.0）: `esp32:esp32:esp32` 向け
  [`examples/BleNotifyWriteBasic/`](examples/BleNotifyWriteBasic/)
  が成功。**Flash 1,126,249 B / 1,310,720 B、
  RAM 42,976 B / 327,680 B**、`--warnings all` で警告なし。
  旧 `BLE2902.h` 削除への追随（新 API への分岐）を含め、
  実コンパイルまで確認済み。実機での通信確認ではない。
- ②実コンパイル（ESP32 core 3.3.13）: ローカルに core 3.3.13 が
  無いため**ローカル未確認**。CI
  （`.github/workflows/compile-examples.yml`）のマトリクスに
  core 4.0.0 と 3.3.13 の両方を入れ、push 時に実コンパイルで
  確認する。
- ③実機: **未実施**。

### 実機確認の要点（実施時）

スマホの BLE スキャナアプリ（nRF Connect / LightBlue 等）での
確認を想定する。

1. ESP32 実機で `BleNotifyWriteBasic`（UUID 生成し直し済み）を
   動かし、スキャナでデバイス名が見えること（広告）、接続できる
   こと、TX 特性の Notify を有効化するとカウンタが1秒ごとに
   届くこと。Notify 有効化前はデータが捨てられず、有効化後の
   `clear()` + `flush()` で保持分が届くこと。
2. スキャナから RX 特性へ Write し、シリアルに受信バイトが出る
   こと。20バイト超の Write と、Notify 側の分割送信（保持分が
   複数 Notify に分かれること）を確認する。
3. 接続を切ると自動で再広告され、再接続できること。保持中の
   送信データが再接続後に送れること。
4. 交渉 MTU を確認すること（core 4.0.0 はコールバック取得、
   core 3.3.13 は既定 23 前提）。NimBLE アダプタとの Flash/RAM
   サイズ比較もこの時点で行う。
5. 制御ループ（サーボ等）と並行させ、`poll` が長時間止まらない
   こと。受信キュー競合（コールバック vs loop）で欠落・破損が
   無いこと。

## ライセンス

[LICENSE](LICENSE)（Low Copyright Custom License v2.4、
Pinstream と同じ文面で名前のみ置換）。日本語版が正文です。
