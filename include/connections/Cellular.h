
#include <Ticker.h>
#include "connections/Connection.h"
#include "OwnSettings.h"
#include "ModemTalk.h"
#include "connections/PatientClient.h"
#define SerialMon Serial
#define SerialAT Serial1
// How the modem library reads. Its own values are made for small chips: 64 bytes at a
// time, which is eighty questions to the modem for one TLS handshake, and waiting
// without ever letting go of the processor, which trips the watchdog of core 0.
#ifndef TINY_GSM_RX_BUFFER
#define TINY_GSM_RX_BUFFER 1024
#endif
#ifndef TINY_GSM_YIELD_MS
#define TINY_GSM_YIELD_MS 1
#endif
#include <TinyGsmClient.h>
#ifdef DUMP_AT_COMMANDS
#include <StreamDebugger.h>
#endif
#include "mbedtls/platform.h"
#include "mbedtls/ssl.h"          // for mbedtls_ssl_session_reset()
#include "mbedtls/ssl_internal.h" // for accessing internal structs if needed
#include <freertos/semphr.h>
#include "SSLClientESP32.h"
#define SSLClient SSLClientESP32

#ifndef cellular_h
#define cellular_h

#ifndef NETWORK_MODE
#define NETWORK_MODE 2
#endif

// Shows whether the modem is switched on. -1: not connected on this board.
#ifndef CELLULAR_IND_PIN
#define CELLULAR_IND_PIN 36
#endif

// Bounds on the (blocking) modem bring-up/recovery sequence. Named so the
// worst-case recovery time is visible and tunable per deployment via build_flags.
#ifndef MODEM_READY_TIMEOUT_MS
#define MODEM_READY_TIMEOUT_MS 60000 // max wait for the modem to answer AT
#endif
#ifndef NETWORK_REGISTRATION_TIMEOUT_MS
// A SIM that roams asks several networks in turn. Two minutes are normal the first time,
// and cutting the power before that makes it start all over again.
#define NETWORK_REGISTRATION_TIMEOUT_MS 180000
#endif
#ifndef CELLULAR_SIGNAL_RETURN_MS
#define CELLULAR_SIGNAL_RETURN_MS 60000 // a network that was lost: how long the modem may look for it by itself
#endif
#ifndef MODEM_SHUTDOWN_MS
#define MODEM_SHUTDOWN_MS 26000 // longest time a SIM7600 needs to switch itself off (hardware manual)
#endif
#ifndef CELLULAR_CONNECT_TIMEOUT_S
#define CELLULAR_CONNECT_TIMEOUT_S 30 // opening one connection to a server
#endif
#ifndef CELLULAR_HANDSHAKE_TIMEOUT_S
#define CELLULAR_HANDSHAKE_TIMEOUT_S 60 // the encrypted greeting. Slow on 2G
#endif
#ifndef CELLULAR_TCP_RESEND_MS
#define CELLULAR_TCP_RESEND_MS 1000 // a lost packet is sent again after this, at the earliest
#endif
#ifndef CELLULAR_UART_BUFFER
#define CELLULAR_UART_BUFFER 4096 // what the modem may say while nobody listens
#endif
#ifndef MODEM_POWER_OFF_SETTLE_MS
#define MODEM_POWER_OFF_SETTLE_MS 2000 // hold after power-down so a wedged modem fully discharges before a cold restart
#endif

    enum class SimType {
        SIM7070,
        SIM7600
    };

typedef struct
{
    float lat;            // degrees, south is negative
    float lon;            // degrees, west is negative
    float speed;          // knots
    float alt;            // metres above the sea
    bool valid;           // false: it hasn't found its place yet, the values mean nothing
    uint8_t satellites;
    float hdop;           // how good it is: below 2 is good, above 10 is a guess
    uint32_t time;        // when, in seconds since 1970 (UTC)
    unsigned long ageMs;  // how long ago that was
} GPSData;

// The modem does one thing at a time, and the main loop, the background task and
// Bluetooth all may ask it something. Whoever holds this may talk.
class ModemHold
{
public:
    explicit ModemHold(uint32_t waitMs = portMAX_DELAY)
        : got(xSemaphoreTakeRecursive(mutex(), waitMs == portMAX_DELAY ? portMAX_DELAY : pdMS_TO_TICKS(waitMs)) == pdTRUE) {}
    ~ModemHold()
    {
        if (got)
            xSemaphoreGiveRecursive(mutex());
    }
    ModemHold(const ModemHold &) = delete;
    ModemHold &operator=(const ModemHold &) = delete;
    explicit operator bool() const { return got; }

private:
    const bool got;
    static SemaphoreHandle_t mutex()
    {
        static SemaphoreHandle_t m = xSemaphoreCreateRecursiveMutex();
        return m;
    }
};

// The serial line to the modem, as the modem library sees it
class ModemLine : public Stream
{
public:
    explicit ModemLine(Stream &wire) : wire(wire) {}
    int available() override { return wire.available(); }
    int peek() override { return wire.peek(); }
    int read() override
    {
        const int c = wire.read();
        return c < 0 ? c : (uint8_t)ear.hear((char)c);
    }
    size_t write(uint8_t b) override { return wire.write(b); }
    size_t write(const uint8_t *buf, size_t size) override { return wire.write(buf, size); }
    void flush() override { wire.flush(); }

    Stream &wire; // for what isn't meant for the library
    hyphen::modem::Ear ear;
};

// One connection through the modem. Sending and receiving are done here and not by the
// library. That gives the modem one second to take a message and to say so, and goes on
// as if nothing had happened when it takes longer: the message goes out twice, or the
// modem waits for the rest of it. And it waits a second for each byte that got lost on
// the way from the modem, a thousand seconds when it restarts in the middle.
class CellularClient : public TinyGsmClient
{
public:
    CellularClient() {}
    CellularClient(TinyGsm &modem, uint8_t mux, ModemLine &line) : TinyGsmClient(modem, mux), line(&line) {}
#ifdef TINY_GSM_MODEM_SIM7600
    using TinyGsmClient::connect;
    using TinyGsmClient::write;
    int connect(const char *host, uint16_t port) override;
    size_t write(uint8_t b) override { return write(&b, 1); }
    // How many bytes it took
    size_t write(const uint8_t *buf, size_t size) override;
    // Waits until the modem has closed it. Opening it again before that fails.
    void stop() override;
    int available() override;
    int read(uint8_t *buf, size_t size) override;
    int read() override
    {
        uint8_t c;
        return read(&c, 1) == 1 ? c : -1;
    }
    uint8_t connected() override;

private:
    // The network closed the internet service since this connection was opened
    bool closed() const { return line == nullptr || line->ear.closed() != closedBefore; }
    ModemLine *line = nullptr;
    uint32_t closedBefore = 0;
    size_t send(const uint8_t *buf, size_t size);
    int fetch();
    // The modem didn't answer. Asking again costs four seconds each time, and the main
    // loop asks often. So this connection is over, until it is opened again.
    bool silent = false;
    bool wentSilent(unsigned long asked) { return silent = millis() - asked >= 2000; }
#endif
};

class CellularSecureClient : public SecureClient, private SSLClient
{
private:
    bool _stopped = true;

    typedef ModemHold Lock;
    PatientClient patient;

public:
    // The modem closed all its connections
    void over() { patient.over(); }

private:

public:
    CellularSecureClient() = default;
    ~CellularSecureClient() override = default;

    // Certificate methods
    void setCACert(const char *rootCA) override
    {
        Lock l;
        SSLClient::setCACert(rootCA);
    }
    void setCertificate(const char *clientCert) override
    {
        Lock l;
        SSLClient::setCertificate(clientCert);
    }
    void setPrivateKey(const char *privateKey) override
    {
        Lock l;
        SSLClient::setPrivateKey(privateKey);
    }
    void setCACertBundle(const uint8_t *bundle) override
    {
        Lock l;
        SSLClient::setCACertBundle(bundle);
    }

    // Underlying transport
    void setClient(Client *client) override
    {
        Lock l;
        patient.use(client);
        SSLClient::setHandshakeTimeout(CELLULAR_HANDSHAKE_TIMEOUT_S); // seconds
        SSLClient::setClient(&patient);
    }

    // PSK / insecure / verify / handshake timeout
    void setPreSharedKey(const char *id, const char *psk) override
    {
        Lock l;
        SSLClient::setPreSharedKey(id, psk);
    }
    void setInsecure() override
    {
        Lock l;
        SSLClient::setInsecure();
    }
    bool verify(const char *fp, const char *host) override
    {
        Lock l;
        return SSLClient::verify(fp, host);
    }
    void setHandshakeTimeout(unsigned long t) override
    {
        Lock l;
        SSLClient::setHandshakeTimeout(t);
    }

    // The library calls stop() itself when it fails, and only that cleans up. It must not
    // count as stopped before, or the next connection goes on inside the broken one.
    int connect(IPAddress ip, uint16_t port) override
    {
        Lock l;
        _stopped = false;
        int rc = SSLClient::connect(ip, port);
        if (rc != 1)
            stop();
        return rc;
    }
    int connect(const char *host, uint16_t port) override
    {
        Lock l;
        _stopped = false;
        int rc = SSLClient::connect(host, port);
        if (rc != 1)
            stop();
        return rc;
    }

    // Data I/O
    size_t write(uint8_t b) override
    {
        if (_stopped)
            return 0;
        Lock l;
        return SSLClient::write(b);
    }
    size_t write(const uint8_t *buf, size_t sz) override
    {
        if (_stopped)
            return 0;
        Lock l;
        return SSLClient::write(buf, sz);
    }
    int available() override
    {
        if (_stopped)
            return 0;
        Lock l;
        return SSLClient::available();
    }
    int read() override
    {
        if (_stopped)
            return -1;
        Lock l;
        return SSLClient::read();
    }
    int read(uint8_t *buf, size_t sz) override
    {
        if (_stopped)
            return -1;
        Lock l;
        return SSLClient::read(buf, sz);
    }
    int peek() override
    {
        if (_stopped)
            return -1;
        Lock l;
        return SSLClient::peek();
    }
    void flush() override
    {
        if (_stopped)
            return;
        Lock l;
        SSLClient::flush();
    }

    // Stop & connected checks
    void stop() override
    {
        Lock l;
        if (!_stopped)
        {
            SSLClient::stop();
            _stopped = true;
        }
    }
    uint8_t connected() override
    {
        if (_stopped)
            return 0;
        Lock l(300);
        if (!l)
            return 1; // somebody is busy with it, and a timer that asks must not wait
        return SSLClient::connected();
    }
    operator bool() override
    {
        Lock l;
        return SSLClient::operator bool();
    }
};

class Cellular : public Connection
{
public:
    Cellular();
    bool connect();
    void disconnect();
    bool clearCredentials();
    bool isConnected();
    SimType getActiveSim();
    void setActiveSim(SimType simType);
    bool on();
    bool off();
    bool keepAlive(uint8_t seconds);
    void restore() override;
    bool init();
    bool maintain();
    // Whether the server can be reached at all. Asks once, costs about 200 bytes.
    bool internetPathTest();
    bool reachable() override;
    bool recover(bool others) override;
    bool looksAfterItself() override { return true; }
    void serverReached() override;
    void keepTrying(bool on) override { trying = on; }
    void notNeeded() override;
    // Whether the modem still runs from before. A restart of the chip leaves its pins as
    // they are, so the supply stays on. After a loss of power it is always off.
    static bool leftOn();
    TinyGsm &getModem();
    Client &getClient() override;
    SecureClient &secureClient() override;
    Client &getNewClient() override;
    SecureClient &getNewSecureClient() override;
    // GPS works without a network, but not without a view of the sky.
    // It stays on until it is switched off: from cold it needs half a minute outside, and
    // much longer behind a window.
    bool enableGPS();
    bool disableGPS();
    bool stopGPS();
    bool getCellularTime(struct tm &);
    // Switches GPS on if it is off, and says what it knows now. Never waits for it.
    GPSData getGPSData();
    Connection &connection() override { return *this; }
    ConnectionClass getClass() { return ConnectionClass::CELLULAR; }
    bool getTime(struct tm &, float &) override;
    String getIMEI();
    String getIMSI();
    String getLocalIP();
    String getModemInfo();
    String getModemModel();
    String getOperator();
    String getProvider();
    int16_t getNetworkMode();
    int16_t getSignalQuality();
    String getSimCCID();
    float getTemperature();
    bool setSimPin(const char *);
    bool setApn(const char *);
    bool reload();
    bool setFunctionality(int);
    bool powerSave(bool);
    bool factoryReset();

private:
#ifdef DUMP_AT_COMMANDS
    StreamDebugger debugger;
#endif
    ModemLine line;
#ifdef DUMP_AT_COMMANDS
#endif
    String simPin = String(hyphen::own::text("sim_pin"));
    CellularClient gsmClient;
    CellularSecureClient sslClient;
    CellularClient secondaryGsmClient;
    CellularSecureClient secondarySslClient;
    uint8_t CELLULAR_CID = 1; // Connection ID for TinyGsmClient
    TinyGsm modem;
    Ticker tick;
    SimType activeSim;
    volatile bool connected;
    String apn = String(hyphen::own::text("apn"));
    void setClient();
    const char *gprsUser = "";
    const char *gprsPass = "";
    void openLine();
    void cutPower();
    volatile bool fromBefore = false; // it runs since before the last restart, and nobody asked for it
    volatile bool powerOn = false; // the supply is on
    volatile bool awake = false;   // and it has answered since
    volatile bool trying = true;   // false: whoever waits for a network stops waiting
    volatile bool closing = false; // it switches itself off, the supply goes after that
    bool indicates = false;        // CELLULAR_IND_PIN says something on this board
    unsigned long closingSince = 0;
    unsigned long cutAt = 0;
    uint8_t keepAliveInterval; // Store the delay interval in seconds
    TaskHandle_t keepAliveHandle = NULL;
    hyphen::modem::Ladder ladder;
    bool pinRefused = false;
    volatile bool inUse = false;   // for the internet, so somebody looks after it
    unsigned long heardAt = 0;     // when it answered while it is only used for GPS
    uint8_t inVain = 0;            // the server could be reached and it still didn't work
    bool placeKnown = false;
    hyphen::modem::Position place;
    unsigned long placeAt = 0;
    // Asked once, they never change
    String imei, imsi, ccid, model;
    int16_t lastSignal = 99, lastMode = 0;
    float lastTemperature = 0;
    bool powerUp(uint32_t waitMs = portMAX_DELAY);
    bool waitUntilAwake();
    bool answers();
    bool initModem();
    bool unlockSim();
    void setupPower();
    void finishShutdown();
    void waitForShutdown();
    bool setupNetwork();
    bool restartRadio();
    bool rouse();
    bool isRegistered();
    bool waitRegistered(unsigned long timeoutMs);
    bool isDataOpen();
    bool openData();
    void closeData();
    bool ask(const char *command, String &answer, uint32_t timeoutMs = 1000);
    String once(String &kept, String (Cellular::*read)(), bool (*right)(const char *));
    String readImei() { return modem.getIMEI(); }
    String readImsi() { return modem.getIMSI(); }
    String readCcid() { return modem.getSimCCID(); }
    String readModel() { return modem.getModemModel(); }
    int getBuildYear();
    bool syncTimeViaCNTP(float tz);
};
#endif