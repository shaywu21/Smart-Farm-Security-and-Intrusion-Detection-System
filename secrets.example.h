#pragma once

// Copy this file to secrets.h in the same Arduino sketch folder.
// Keep secrets.h out of source control and do not share it publicly.

const char* WIFI_SSID = "YOUR_WIFI_NAME";
const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";
const char* BOT_TOKEN = "YOUR_TELEGRAM_BOT_TOKEN";
const char* CHAT_ID = "YOUR_TELEGRAM_CHAT_ID";

// Proof-of-concept firmware uses WiFiClientSecure::setInsecure(), so no CA
// certificate is required. Certificate verification should be restored before
// deploying this project beyond a controlled demonstration.
