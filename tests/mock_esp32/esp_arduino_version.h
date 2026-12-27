// モック (ホスト構文確認専用。実 ESP32 コアではない)
// BLESTREAM_MOCK_CORE=4 で core 4.0.0、=3 (既定) で core 3.3.13
// 相当のバージョン定数を定義し、アダプタの分岐を切り替える。
#ifndef MOCK_ESP_ARDUINO_VERSION_H
#define MOCK_ESP_ARDUINO_VERSION_H
#define ESP_ARDUINO_VERSION_VAL(major, minor, patch) \
    ((major << 16) | (minor << 8) | (patch))
#if defined(BLESTREAM_MOCK_CORE) && BLESTREAM_MOCK_CORE >= 4
#define ESP_ARDUINO_VERSION_MAJOR 4
#define ESP_ARDUINO_VERSION_MINOR 0
#define ESP_ARDUINO_VERSION_PATCH 0
#else
#define ESP_ARDUINO_VERSION_MAJOR 3
#define ESP_ARDUINO_VERSION_MINOR 3
#define ESP_ARDUINO_VERSION_PATCH 13
#endif
#define ESP_ARDUINO_VERSION \
    ESP_ARDUINO_VERSION_VAL(ESP_ARDUINO_VERSION_MAJOR, \
                            ESP_ARDUINO_VERSION_MINOR, \
                            ESP_ARDUINO_VERSION_PATCH)
#endif
