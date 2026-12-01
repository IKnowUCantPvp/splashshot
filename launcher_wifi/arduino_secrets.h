// arduino_secrets.h - Wi-Fi + broker settings. SAME values on all 3 boards.
// (Copy of this file lives in tray_wifi/ and launcher_wifi/.)

// 1st choice: Penn's device network. Register each board's MAC first (mac_address.ino),
// then copy the password the portal shows you (the "?" next to "How do I connect my device?").
#define WIFI_SSID_1 "AirPennNet-Device"
#define WIFI_PASS_1 "PASTE_PENN_DEVICE_PASSWORD_HERE"

// 2nd choice (backup): a phone hotspot. Leave "" to skip it.
#define WIFI_SSID_2 ""
#define WIFI_PASS_2 ""

// Public MQTT broker (free, no account). The app uses the same one.
#define MQTT_BROKER "broker.hivemq.com"

// Our private-ish channel on that broker. Must match the app's "Topic" setting.
#define TOPIC_ROOT "splashshot/t01-3ec2e5"
