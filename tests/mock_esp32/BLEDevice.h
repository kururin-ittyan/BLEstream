// モック (ホスト構文確認専用。実 ESP32 コアではない)
#ifndef MOCK_BLEDEVICE_H
#define MOCK_BLEDEVICE_H
#include "BLEUtils.h"
class BLEDevice {
public:
    static void init(const char *) {}
    static BLEServer *createServer() {
        static BLEServer server;
        return &server;
    }
    static BLEAdvertising *getAdvertising() {
        static BLEAdvertising adv;
        return &adv;
    }
    static void startAdvertising() {}
};
#endif
