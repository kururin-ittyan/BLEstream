# Changelog

## 0.1.0 (2026-12-27) — 初期開発版

初期開発版。Stream_plann のプロトタイプを独立ライブラリ構成
（taskwith）へ切り出し、ESP32 core 4.0.0 非互換を修正した。
実機未検証。

- コア `src/BLEstream.h`: BLE Peripheral 接続状態遷移
  (Idle / Advertising / Connected)、切断時の自動再広告、
  Notify/Write 送受信バッファ (未接続時保持、MTU 分割、
  送信頻度制限、Notify 失敗時の pending 保持)、
  good/fail/eof sticky 状態語彙。C++11 ヘッダオンリー、
  仮想関数なし、時刻は呼び出し側注入。
- `src/BLEstreamEsp32.h` (opt-in): ESP32 BLE アダプタを
  `ESP_ARDUINO_VERSION` 分岐で両対応化。
  - core 4.0.0 以降: 削除された `BLE2902.h` / `BLEDevice` への
    依存を除去し、新 API (`<BLE.h>`、`BLE.begin()` /
    `BLE.createServer()`、ハンドル型、`BLEProperty` /
    `BLEPermission`) へ写像。Notify 特性の CCCD (0x2902) は
    スタック自動生成に任せる。交渉済み MTU を接続/MTU 変更
    コールバックから取得。
  - core 3.3.13 以前: 旧 API のまま `BLE2902` を明示的に付ける。
  - Notify 購読 (CCCD) の意味論を両コアで統一: 未購読では
    送らず pending 保持 + fail とし、購読後に `clear()` +
    `flush()` で保持分を送れる (従来は未購読でも送信成功扱いで
    データが黙って消え得た)。
  - Write コールバックの値取得を1回に統一 (旧 API 側)。
- `src/RAMstream.h`: 送受信中継用の固定長リングバッファを同梱。
- 例: `BleNotifyWriteBasic` (ESP32、UUID はプレースホルダ)、
  `BleCoreMockNano` (Nano + モック)。
- ホストテスト (145 checks) とアダプタ構文テスト
  (core 3.x 形 12 checks / core 4.x 形 14 checks)、
  CI (ホスト + sanitize、Nano / ESP32 core 4.0.0・3.3.13
  実コンパイル)。
- LICENSE: Pinstream と同じ Low Copyright Custom License v2.4
  (名前のみ BLEstream に置換)。

検証: ホスト 145 checks 全通過 (通常 + ASan/UBSan、
アダプタ構文テスト両形含む)、Nano 実コンパイル成功
(Flash 3,062B / RAM 467B)、ESP32 core 4.0.0 実コンパイル成功
(Flash 1,126,249B / RAM 42,976B、警告なし)。

未検証: 実機全般 (広告・接続・購読・Notify/Write・MTU 交渉)、
ESP32 core 3.3.13 実コンパイル (ローカルに無く CI で確認)、
NimBLE 比較。
