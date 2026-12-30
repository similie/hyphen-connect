#include "connections/WiFiConnection.h"

WiFiConnection::WiFiConnection() : connected(false)
{
    networksLock = xSemaphoreCreateMutex();
}

WiFiConnection::WiFiConnection(const char *ssid, const char *password) : WiFiConnection()
{
    this->ssid = ssid;
    this->password = password;
}

bool WiFiConnection::getTime(struct tm &timeinfo, float &timezone)
{
    return false;
}

bool WiFiConnection::powerSave(bool on)
{
    return true;
}

// Add a new network and save to preferences. It is the first one to be tried.
bool WiFiConnection::addNetwork(const char *ssid, const char *password)
{
    xSemaphoreTake(networksLock, portMAX_DELAY);
    const bool added = networks.add(ssid, password);
    if (added)
    {
        networksChanged = networksChanged + 1;
    }
    xSemaphoreGive(networksLock);
    Log.notice(added ? F("Saved network %s" CR) : F("Can't save network %s" CR), ssid);
    return added;
}

// Initialize WiFi in station mode
bool WiFiConnection::init()
{
    Log.noticeln("Initializing WiFi...");
    if (!preferencesInitialized)
    {
        preferencesInitialized = true;
        preferences.begin("wifi_config", false);
        xSemaphoreTake(networksLock, portMAX_DELAY);
        networks.begin(preferences, ssid, password);
        xSemaphoreGive(networksLock);
    }
    on();
    return connect();
}

// Connect to the first available network in the list
bool WiFiConnection::connect()
{
    Log.noticeln("Connecting to WiFi...");
    if (isConnected())
    {
        return true;
    }
    Log.notice(F("We have these networks %d" CR), networks.count());
    uint32_t seen = networksChanged;
    for (int i = 0; i < networks.count(); i++)
    {
        xSemaphoreTake(networksLock, portMAX_DELAY);
        const hyphen::wifi::Network network = networks.at(i);
        xSemaphoreGive(networksLock);
        Log.notice(F("Connecting to %s" CR), network.ssid);

        WiFi.begin(network.ssid, network.password);
        unsigned long startAttemptTime = millis();
        // Wait up to 10 seconds for connection
        while (WiFi.status() != WL_CONNECTED && millis() - startAttemptTime < 10000 && seen == networksChanged)
        {
            coreDelay(100);
        }
        if (seen != networksChanged)
        {
            // Somebody just added one. It is the first now, so start over.
            seen = networksChanged;
            WiFi.disconnect();
            i = -1;
            continue;
        }

        if (WiFi.status() == WL_CONNECTED)
        {
            connected = true;
            Log.notice(F("Connected to %s" CR), network.ssid);
            return true;
        }
        else
        {
            Log.notice(F("Failed to connect to %s" CR), network.ssid);
        }
    }
    coreDelay(10000);
    connected = false;
    return false; // Return false if no network could be connected to
}

// Disconnect from WiFi
void WiFiConnection::disconnect()
{
    WiFi.disconnect();
    connected = false;
}

// Check if WiFi is connected
bool WiFiConnection::isConnected()
{
    connected = WiFi.status() == WL_CONNECTED;
    return connected;
}

// Power on WiFi
bool WiFiConnection::on()
{
#if defined(HYPHEN_WIFI_AP_ENABLE) && HYPHEN_WIFI_AP_ENABLE == 1
    // AP + STA so we can host camera LAN while also using WiFi backhaul
    WiFi.mode(WIFI_AP_STA);

#ifndef HYPHEN_WIFI_AP_IP_0
#define HYPHEN_WIFI_AP_IP_0 192
#endif
#ifndef HYPHEN_WIFI_AP_IP_1
#define HYPHEN_WIFI_AP_IP_1 168
#endif
#ifndef HYPHEN_WIFI_AP_IP_2
#define HYPHEN_WIFI_AP_IP_2 4
#endif
#ifndef HYPHEN_WIFI_AP_IP_3
#define HYPHEN_WIFI_AP_IP_3 1
#endif
#ifndef HYPHEN_WIFI_AP_MASK_0
#define HYPHEN_WIFI_AP_MASK_0 255
#endif
#ifndef HYPHEN_WIFI_AP_MASK_1
#define HYPHEN_WIFI_AP_MASK_1 255
#endif
#ifndef HYPHEN_WIFI_AP_MASK_2
#define HYPHEN_WIFI_AP_MASK_2 255
#endif
#ifndef HYPHEN_WIFI_AP_MASK_3
#define HYPHEN_WIFI_AP_MASK_3 0
#endif

#ifndef HYPHEN_WIFI_AP_SSID
#define HYPHEN_WIFI_AP_SSID String("Hyphen-") + DEVICE_PUBLIC_ID
#endif
#ifndef HYPHEN_WIFI_AP_PASS
#define HYPHEN_WIFI_AP_PASS "hyphen1234"
#endif

#ifndef HYPHEN_HIDE_WIFI_AP
#define HYPHEN_HIDE_WIFI_AP 0
#endif

    // Configure + start AP
    IPAddress apIP(
        HYPHEN_WIFI_AP_IP_0, HYPHEN_WIFI_AP_IP_1, HYPHEN_WIFI_AP_IP_2, HYPHEN_WIFI_AP_IP_3);
    IPAddress apGW = apIP;
    IPAddress apMask(
        HYPHEN_WIFI_AP_MASK_0, HYPHEN_WIFI_AP_MASK_1, HYPHEN_WIFI_AP_MASK_2, HYPHEN_WIFI_AP_MASK_3);

    WiFi.softAPConfig(apIP, apGW, apMask);
    String ssidValue = HYPHEN_WIFI_AP_SSID;
    const char *ssid = ssidValue.c_str();
    const char *pass = HYPHEN_WIFI_AP_PASS;

    int ch =
#ifdef HYPHEN_WIFI_AP_CHANNEL
        HYPHEN_WIFI_AP_CHANNEL
#else
        6
#endif
        ;

    int maxClients =
#ifdef HYPHEN_WIFI_AP_MAX_CLIENTS
        HYPHEN_WIFI_AP_MAX_CLIENTS
#else
        4
#endif
        ;

    bool ok = WiFi.softAP(ssid, pass, ch, HYPHEN_HIDE_WIFI_AP /*hidden*/, maxClients);

    Log.notice(F("WiFi AP %s SSID=%s IP=%s" CR),
               ok ? "OK" : "FAIL",
               ssid,
               WiFi.softAPIP().toString().c_str());
#else
    // Default legacy behavior
    WiFi.mode(WIFI_STA);
#endif
    return true;
}

// Power off WiFi
bool WiFiConnection::off()
{

    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    connected = false;
    return true;
}

NetworkInfo WiFiConnection::getNetworkInfo()
{
    NetworkInfo info;
    // Simple string fields
    info.ssid = WiFi.SSID();
    info.bssid = WiFi.BSSIDstr();
    info.rssi = WiFi.RSSI();
    info.channel = WiFi.channel();
    WiFi.encryptionType(info.encryption);

    // IP information
    info.localIP = WiFi.localIP();
    info.gatewayIP = WiFi.gatewayIP();
    info.subnetMask = WiFi.subnetMask();

    // DNS (Arduino-ESP32 gives up to two DNS servers)
    info.dns1 = WiFi.dnsIP(0);
    info.dns2 = WiFi.dnsIP(1);

    return info;
}

// Keep the connection alive by reconnecting if disconnected
bool WiFiConnection::keepAlive(uint8_t maxRetries)
{
    if (!isConnected())
    {
        uint8_t attempts = 0;
        while (!connect() && attempts < maxRetries)
        {
            attempts++;
            coreDelay(1000); // Retry delay
        }
    }
    return isConnected();
}

// Maintain the connection (reconnect if disconnected)
bool WiFiConnection::maintain()
{
    return isConnected();
}

// Return a pointer to the WiFi client
Client &WiFiConnection::getClient()
{
    return client;
}

SecureClient &WiFiConnection::secureClient()
{
    return sslClient;
}
Client &WiFiConnection::getNewClient()
{
    return secondaryClient;
}
SecureClient &WiFiConnection::getNewSecureClient()
{
    // Completely independent TLS context
    return secondarySslClient;
}