// モック (ホスト構文確認専用。実 ESP32 コアではない)
// core 3.3.13 旧 API の BLE2902 (CCCD)。購読状態はテストが
// setNotifications() で切り替える (既定は購読済み)。
#ifndef MOCK_BLE2902_H
#define MOCK_BLE2902_H
#include "BLEUtils.h"
class BLE2902 : public BLEDescriptor {
    bool notifications_;
    bool indications_;
public:
    BLE2902() : notifications_(true), indications_(false) {}
    bool getNotifications() { return notifications_; }
    bool getIndications() { return indications_; }
    void setNotifications(bool v) { notifications_ = v; }
    void setIndications(bool v) { indications_ = v; }
};
#endif
