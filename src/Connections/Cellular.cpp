#include "connections/Cellular.h"

using hyphen::modem::Step;

// A question from somewhere else must not wait for a whole handshake.
static const uint32_t ASK_WAIT_MS = 300;

#ifdef TINY_GSM_MODEM_SIM7600
size_t CellularClient::write(const uint8_t *buf, size_t size)
{
    ModemHold hold(5000);
    size_t done = 0;
    while (hold && at != nullptr && !silent && !closed() && done < size)
    {
        const size_t left = size - done;
        const size_t taken = send(buf + done, left > PatientClient::PIECE ? PatientClient::PIECE : left);
        if (taken == 0)
        {
            break;
        }
        done += taken;
    }
    return done;
}

size_t CellularClient::send(const uint8_t *buf, size_t size)
{
    at->maintain();
    at->sendAT(GF("+CIPSEND="), mux, ',', (uint16_t)size);
    const int8_t prompt = at->waitResponse(10000L, GF(">"));
    if (prompt != 1)
    {
        // Refused, nothing was sent. Or no word at all: then it may still be coming, and
        // the modem would take whatever is said next for the message.
        silent = prompt == 0;
        return 0;
    }
    at->stream.write(buf, size);
    at->stream.flush();
    if (at->waitResponse(20000L, GF(AT_NL "+CIPSEND:")) != 1)
    {
        silent = true;
        return 0;
    }
    const int taken = hyphen::modem::sent(at->stream.readStringUntil('\n').c_str());
    if (taken < 0)
    {
        sock_connected = false;
        return 0;
    }
    return taken;
}

int CellularClient::available()
{
    ModemHold hold(ASK_WAIT_MS);
    if (!hold || at == nullptr || silent)
    {
        return 0;
    }
    if (closed())
    {
        sock_connected = false;
        sock_available = 0; // what the modem still had is gone with it
    }
    if (rx.size() > 0 || closed())
    {
        return rx.size() + sock_available;
    }
    const unsigned long asked = millis();
    const int waiting = TinyGsmClient::available();
    return waiting == 0 && wentSilent(asked) ? 0 : waiting;
}

int CellularClient::read(uint8_t *buf, size_t size)
{
    ModemHold hold(ASK_WAIT_MS);
    if (!hold)
    {
        return 0;
    }
    size_t done = 0;
    while (at != nullptr && !silent && done < size)
    {
        if (rx.size() > 0)
        {
            const size_t part = size - done < (size_t)rx.size() ? size - done : rx.size();
            rx.get(buf + done, part);
            done += part;
            continue;
        }
        if (sock_available == 0 && available() == 0)
        {
            break;
        }
        const int got = fetch();
        if (got < 0)
        {
            silent = true;
        }
        if (got <= 0)
        {
            break;
        }
    }
    return done > 0 ? (int)done : silent ? -1 : 0;
}

// Takes what the modem has for this connection. -1: some of it got lost, and what follows
// is of no use to anybody then.
int CellularClient::fetch()
{
    const int most = rx.free() < sock_available ? rx.free() : sock_available;
    at->sendAT(GF("+CIPRXGET=2,"), mux, ',', (uint16_t)most);
    int coming = 0, left = 0, head = 0;
    while (head == 0)
    {
        const int8_t answer = at->waitResponse(2000L, GF("+CIPRXGET:"), GFP(GSM_ERROR));
        if (answer != 1)
        {
            sock_available = 0;
            return answer == 2 ? 0 : -1; // refused: closed, and nothing left
        }
        head = hyphen::modem::received(at->stream.readStringUntil('\n').c_str(), coming, left);
        got_data = got_data || head == 0;
    }
    if (head < 0 || coming > most)
    {
        return -1;
    }
    uint8_t part[128];
    for (int missing = coming; missing > 0;)
    {
        const size_t want = missing < (int)sizeof(part) ? missing : sizeof(part);
        const size_t came = line->wire.readBytes(part, want);
        rx.put(part, came);
        if (came < want)
        {
            return -1;
        }
        missing -= came;
    }
    sock_available = left;
    at->waitResponse();
    return coming;
}

uint8_t CellularClient::connected()
{
    ModemHold hold(ASK_WAIT_MS);
    if (!hold || at == nullptr || silent)
    {
        return !hold && sock_connected;
    }
    return closed() ? available() > 0 : TinyGsmClient::connected();
}

int CellularClient::connect(const char *host, uint16_t port)
{
    ModemHold hold(CELLULAR_CONNECT_TIMEOUT_S * 1000UL);
    if (!hold || at == nullptr)
    {
        return 0;
    }
    silent = false;
    closedBefore = line->ear.closed();
    // When the server hung up, the modem refuses the same connection for half a second.
    for (int more = 4;; more--)
    {
        const unsigned long asked = millis();
        if (TinyGsmClient::connect(host, port, CELLULAR_CONNECT_TIMEOUT_S))
        {
            return 1;
        }
        if (more == 0 || millis() - asked >= 1000)
        {
            return 0;
        }
        coreDelay(500);
    }
}

void CellularClient::stop()
{
    ModemHold hold(5000); // if somebody is busy, connect() closes it later
    sock_connected = false;
    if (!hold || at == nullptr)
    {
        return;
    }
    rx.clear();
    sock_available = 0;
    got_data = false;
    if (silent || closed())
    {
        return;
    }
    at->sendAT(GF("+CIPCLOSE="), mux);
    if (at->waitResponse(5000L, GF(AT_NL "+CIPCLOSE:"), GFP(GSM_ERROR)) == 1 &&
        hyphen::modem::sent(at->stream.readStringUntil('\n').c_str()) != 0)
    {
        at->waitResponse(200L); // it was closed already, then an ERROR follows
    }
}
#endif

// Says over a restart that it was this library that switched the supply on, and not
// something else on that pin. After a loss of power it can hold anything.
static RTC_NOINIT_ATTR uint32_t switchedOn;
static const uint32_t SWITCHED_ON = 0x51A7600E;

bool Cellular::leftOn()
{
    return switchedOn == SWITCHED_ON && digitalRead(CELLULAR_POWER_PIN) == HIGH;
}

Cellular::Cellular()
#ifdef DUMP_AT_COMMANDS
    : debugger(SerialAT, SerialMon), line(debugger), modem(line), gsmClient(modem, 0, line), secondaryGsmClient(modem, 1, line)
#else
    : line(SerialAT), modem(line), gsmClient(modem, 0, line), secondaryGsmClient(modem, 1, line)
#endif
{
    activeSim = SimType::SIM7600;
    connected = false;
    fromBefore = leftOn();
    pinMode(CELLULAR_POWER_PIN, OUTPUT);
    pinMode(CELLULAR_POWER_PIN_AUX, OUTPUT);
    digitalWrite(CELLULAR_POWER_PIN_AUX, LOW); // HIGH presses the modem's power key
}

TinyGsm &Cellular::getModem()
{

    return modem;
}

Client &Cellular::getClient()
{
    return gsmClient;
}
SecureClient &Cellular::secureClient()
{
    sslClient.setClient(&getClient());
    return sslClient;
}

Client &Cellular::getNewClient()
{
    return secondaryGsmClient;
}

SecureClient &Cellular::getNewSecureClient()
{
    secondarySslClient.setClient(&getNewClient());
    return secondarySslClient;
}

// Active NTP sync via AT+CNTP
bool Cellular::syncTimeViaCNTP(float tz)
{
    // Configure the NTP server and timezone offset (using pool.ntp.org and UTC offset 0)
    char cNTPCommand[64];
    // in quarters of an hour: +5:30 is 22
    snprintf(cNTPCommand, sizeof(cNTPCommand), "+CNTP=\"pool.ntp.org\",%d", (int)lroundf(tz * 4));
    modem.sendAT(cNTPCommand);

    if (modem.waitResponse() != 1)
    {
        Log.warningln("Failed to set NTP server via CNTP.");
        return false;
    }

    // Trigger NTP synchronization
    modem.sendAT("+CNTP");
    // 0: the clock is set
    if (modem.waitResponse(10000L, "+CNTP:") != 1 || modem.stream.readStringUntil('\n').toInt() != 0)
    {
        Log.warningln("NTP synchronization via CNTP failed.");
        return false;
    }

    // Optionally, read the updated time for debugging
    String updatedTime = modem.getGSMDateTime(DATE_TIME);
    if (updatedTime.length() == 0)
    {
        Log.warningln("Failed to retrieve updated time via AT+CCLK.");
        return false;
    }
    Log.notice(F("Updated time from modem: %s" CR), updatedTime.c_str());
    return true;
}

// Combined function to sync time and then retrieve it
bool Cellular::getTime(struct tm &timeinfo, float &timezone)
{
    if (!isConnected())
    {
        Log.warningln("Not connected to cellular network.");
        return false;
    }

    ModemHold hold(5000);
    if (!hold)
    {
        return false;
    }
    // First, attempt to actively sync time via AT+CNTP.
    // (Even if this fails, we try to get time from the modem's built-in methods.)
    bool syncOk = syncTimeViaCNTP(timezone);
    if (!syncOk)
    {
        Log.warningln("Active CNTP sync failed; falling back to modem network time.");
    }

    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;

    // Try using the modem's getNetworkTime() first.
    if (!modem.getNetworkTime(&year, &month, &day, &hour, &minute, &second, &timezone))
    {
        Log.notice(F("getNetworkTime() failed. Attempting fallback using GSM DateTime." CR));
        // Fallback: get the GSM date/time string (expected format: "yy/mm/dd,hh:mm:ss+tz")
        String networkTime = modem.getGSMDateTime(DATE_TIME);
        if (networkTime.length() == 0)
        {
            Log.warningln("Failed to get network time: GSM DateTime string is empty.");
            return false;
        }
        // Parse the string; note that %f captures a fractional timezone (after skipping the sign with %*c)
        int ret = sscanf(networkTime.c_str(), "%d/%d/%d,%d:%d:%d%*c%f",
                         &year, &month, &day, &hour, &minute, &second, &timezone);
        if (ret < 7)
        {
            Log.warning("Failed to parse GSM date/time string: ");
            Log.warningln(F("%s"), networkTime);
            return false;
        }
    }

    // Convert a two-digit year to a full year if needed
    if (year < 100)
    {
        year += (year < 70) ? 2000 : 1900;
    }

    // Dynamically adjust the year if it is far ahead relative to our build year.
    int buildYear = getBuildYear();
    // If the reported year exceeds the build year by more than 2 years, assume it needs correction.
    if (year > buildYear + 2)
    {
        int offset = year - buildYear;
        Log.warning("Reported year (");
        Log.warning(F("%s"), String(year));
        Log.warning(") is far ahead of build year (");
        Log.warning(F("%s"), String(buildYear));
        Log.warningln("), applying correction.");
        year -= offset;
    }

    // Validate the parsed date/time components
    if (month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59)
    {
        Log.warningln("Invalid date/time received.");
        return false;
    }

    // Populate the tm structure
    timeinfo.tm_year = year - 1900;
    timeinfo.tm_mon = month - 1;
    timeinfo.tm_mday = day;
    timeinfo.tm_hour = hour;
    timeinfo.tm_min = minute;
    timeinfo.tm_sec = second;
    timeinfo.tm_isdst = -1;

    Log.notice(F("Time updated: %d-%d-%d %d:%d:%d, timezone: %F" CR),
               year, month, day, hour, minute, second, timezone);
    return true;
}
// Helper to extract the build year from __DATE__ (format "Mmm dd yyyy")
int Cellular::getBuildYear()
{
    char yearStr[5] = {0};
    // __DATE__ format: "Mmm dd yyyy" e.g., "Mar 27 2025"
    strncpy(yearStr, __DATE__ + 7, 4);
    return atoi(yearStr);
}
/**
 * @brief Where the device is, as far as the modem knows
 *
 * Switches GPS on the first time and returns at once. Ask again later: from cold the
 * modem needs about half a minute under the open sky, and the place is good when
 * `valid` is true. What was found last stays, with its age.
 */
GPSData Cellular::getGPSData()
{
    powerUp(ASK_WAIT_MS); // on WiFi the modem is off. It answers in about 17 seconds
    if (!enableGPS())
    {
        ModemHold hold(ASK_WAIT_MS);
        if (hold && !inUse && powerOn && !closing && millis() - heardAt > MODEM_READY_TIMEOUT_MS)
        {
            Log.warningln("[diag] the modem is silent, switching it off and on for GPS");
            off();
        }
    }
    else
    {
        ModemHold hold(ASK_WAIT_MS);
        hyphen::modem::Position now;
        // After it lost the sky the modem goes on saying the last place, with its old time.
        if (hold && hyphen::modem::position(modem.getGPSraw().c_str(), now) &&
            (!placeKnown || now.time != place.time))
        {
            place = now;
            placeAt = millis();
            placeKnown = true;
        }
    }
    GPSData data = {};
    if (placeKnown)
    {
        data.lat = place.lat;
        data.lon = place.lon;
        data.speed = place.speed;
        data.alt = place.altitude;
        data.valid = true;
        data.satellites = place.satellites;
        data.hdop = place.hdop;
        data.time = place.time;
        data.ageMs = millis() - placeAt;
    }
    return data;
}

// Power setup for the modem
void Cellular::setupPower()
{
    digitalWrite(CELLULAR_POWER_PIN_AUX, LOW);
    digitalWrite(CELLULAR_POWER_PIN, HIGH);
    switchedOn = SWITCHED_ON;
    coreDelay(300);
    // this is the action for the SIM7600, other sims may have different power requirements
    digitalWrite(CELLULAR_POWER_PIN_AUX, HIGH);
    coreDelay(500);
    digitalWrite(CELLULAR_POWER_PIN_AUX, LOW);
}

bool Cellular::powerUp(uint32_t waitMs)
{
    // Two tasks at the same time would press the key twice, and twice is off.
    ModemHold hold(waitMs);
    if (!hold || powerOn)
    {
        return powerOn;
    }
    if (cutAt != 0 && millis() - cutAt < MODEM_POWER_OFF_SETTLE_MS)
    {
        return false; // a modem that hangs has to lose all its power first
    }
    setupPower();
    openLine();
    return true;
}

// From here on the modem is ours. Whether it answers is another question.
void Cellular::openLine()
{
    tick.detach();
#if CELLULAR_IND_PIN >= 0
    pinMode(CELLULAR_IND_PIN, INPUT);
#endif
    SerialAT.end(); // or the size of the buffer can't be changed
    SerialAT.setRxBufferSize(CELLULAR_UART_BUFFER);
    SerialAT.begin(UART_BAUD, SERIAL_8N1, CELLULAR_PIN_RX, CELLULAR_PIN_TX);
    // The longest pause inside one answer. The library waits this long for each of its ten
    // connections, so with a full second a dead modem stops everything for 13 seconds.
    line.setTimeout(150);
    line.wire.setTimeout(150);
    awake = false;
    fromBefore = false;
    heardAt = millis();
    powerOn = true;
}

bool Cellular::answers()
{
    ModemHold hold;
    return modem.testAT(1500U);
}

// From power to the first answer a SIM7600 takes about 17 seconds.
bool Cellular::waitUntilAwake()
{
    const unsigned long started = millis();
    while (powerOn && !closing && millis() - started < MODEM_READY_TIMEOUT_MS)
    {
        if (answers())
        {
            Log.noticeln("Modem is ready after %l ms.", millis() - started);
            awake = true;
            return true;
        }
        coreDelay(500);
    }
    Log.errorln("The modem doesn't answer.");
    return false;
}

void Cellular::cutPower()
{
    digitalWrite(CELLULAR_POWER_PIN, LOW);
    digitalWrite(CELLULAR_POWER_PIN_AUX, LOW);
    switchedOn = 0;
}

// The supply goes when the modem has finished, and not before: it writes to its memory
// while it switches off. Called by a timer, so that nobody has to wait for it.
void Cellular::finishShutdown()
{
    if (!closing)
    {
        return;
    }
    const unsigned long since = millis() - closingSince;
    bool off = since >= MODEM_SHUTDOWN_MS;
#if CELLULAR_IND_PIN >= 0
    off = off || (indicates && since >= 3000 && digitalRead(CELLULAR_IND_PIN) == LOW);
#endif
    if (off)
    {
        cutPower();
        cutAt = millis();
        powerOn = false;
        closing = false;
    }
}

void Cellular::waitForShutdown()
{
    while (closing)
    {
        coreDelay(100);
        if (millis() - closingSince > MODEM_SHUTDOWN_MS + 2000)
        {
            finishShutdown(); // there was no timer for it
        }
    }
    while (!powerOn && cutAt != 0 && millis() - cutAt < MODEM_POWER_OFF_SETTLE_MS)
    {
        coreDelay(100);
    }
}

bool Cellular::init()
{
    if (!on())
    {
        Log.errorln("Failed network connection.");
        return false;
    }

    if (connect())
    {
        Log.noticeln("Connected to network.");
        return true; // keepAlive(30);
    }
    Log.errorln("Failed to connect.");

    return false;
}

bool Cellular::powerSave(bool on)
{
    return setFunctionality((int)on);
}

bool Cellular::setFunctionality(int func)
{
    String cmd = String("+CFUN=") + String(func);
    Log.noticeln("Configuring Functionality context: %s", cmd.c_str());
    ModemHold hold(5000);
    if (!hold)
    {
        return false;
    }
    modem.sendAT(cmd.c_str());
    if (modem.waitResponse(10000L) != 1)
    {
        Log.errorln("Failed to function mode");
        return false;
    }
    return true;
}

// Turn on the modem
bool Cellular::on()
{
    {
        ModemHold hold; // or stopGPS could switch it off as one that nobody uses
        inUse = true;
    }
    waitForShutdown();
    powerUp();
    if (awake && !answers())
    {
        rouse();
    }
    return waitUntilAwake() && initModem();
}
// Turn off the modem. Returns at once, the modem takes a few more seconds.
bool Cellular::off()
{
    ModemHold hold;
    connected = false;
    inUse = false;
    if (closing)
    {
        return true;
    }
    if (fromBefore)
    {
        openLine();
        awake = answers();
    }
    if (!powerOn)
    {
        cutPower();
        return true;
    }
    bool polite = false;
    if (awake)
    {
#if CELLULAR_IND_PIN >= 0
        indicates = digitalRead(CELLULAR_IND_PIN) == HIGH; // or it says nothing on this board
#endif
        polite = modem.testAT(1500U) && modem.poweroff();
    }
    awake = false;
    // One that doesn't answer won't switch itself off either.
    closingSince = polite ? millis() : millis() - MODEM_SHUTDOWN_MS;
    closing = true;
    if (polite)
    {
        tick.attach_ms(250, +[](Cellular *modem) { modem->finishShutdown(); }, this);
    }
    else
    {
        finishShutdown();
    }
    Log.infoln("[diag] cellular switched off, it %s", polite ? "answered" : "was silent");
    return true;
}

// Without this it would stay in the network, and use power, for as long as WiFi works.
void Cellular::notNeeded()
{
    ModemHold hold;
    if (fromBefore)
    {
        Log.noticeln("The modem still runs from before the restart. Switching it off.");
        off();
    }
}

bool Cellular::reload()
{
    disconnect();
    off();
    coreDelay(1000);
    return init();
}

// Call this after your modem object is initialized but before you try to use it
/**
 * @brief Factory reset the modem to default settings
 * @note this function is not having an impact on stuck sims - it has so far been somewhat inert
 */
bool Cellular::factoryReset()
{ // just get out of it until we can test it better
    if (true)
    {
        return true;
    }
    modem.sendAT("+COPS=2"); // deregister from network
    modem.waitResponse(10000L);
    // 3. Reset network selection and mode to auto
    modem.sendAT("+COPS=0"); // auto network selection
    modem.waitResponse();
    // modem.sendAT("+CNMP=2"); // auto mode (2G/3G/LTE)
    // modem.waitResponse();
    // (AT+CNBP to reset band mask is usually not needed if using AT&F)
    // 4. Load factory defaults and save to NVRAM
    modem.sendAT("&F"); // factory default profile [oai_citation_attribution:14‡manualslib.com](https://www.manualslib.com/manual/1889278/Simcom-Sim7500-Series.html#:~:text=,value)
    modem.waitResponse();
    modem.sendAT("&W"); // save profile to NVRAM [oai_citation_attribution:15‡manualslib.com](https://www.manualslib.com/manual/1889278/Simcom-Sim7500-Series.html#:~:text=%2A%20,The%20User%20Setting%20To%20Me)
    modem.waitResponse();

    // 5. Reboot the modem to apply changes
    modem.sendAT("+CFUN=6");         // reboot module [oai_citation_attribution:16‡docs.monogoto.io](https://docs.monogoto.io/getting-started/general-device-configurations/iot-devices/simcom-sim7600g-h#:~:text=Reset%20the%20modem%20to%20its,default%20configuration)
    modem.waitResponse(5000L, "OK"); // (No waitResponse here because modem will reset immediately)
    modem.sendAT("+CFUN=1,1");
    modem.waitResponse(5000L, "OK");

    coreDelay(2000);

    return true;
}

// The gentle help for a modem that is silent. It was told to expect a message and didn't
// get all of it, so it takes everything it hears for the rest. Blank lines do no harm when
// it was something else.
bool Cellular::rouse()
{
    ModemHold hold;
    uint8_t blank[100];
    memset(blank, '\r', sizeof(blank));
    for (int i = 0; i < 16; i++) // more than the longest message
    {
        modem.stream.write(blank, sizeof(blank));
    }
    modem.stream.flush();
    coreDelay(300);
    modem.streamClear();
    const bool worked = modem.testAT(3000U);
    Log.warningln("[diag] the modem was silent, %s", worked ? "it answers again" : "and still is");
    return worked;
}

// Initialize the modem
bool Cellular::initModem()
{
    {
        ModemHold hold;
        if (!modem.init())
        {
            Log.errorln("The modem can't use its SIM card.");
            return false;
        }
    }
    return unlockSim() && setupNetwork();
}

// A SIM card takes three wrong PINs and is then locked for good. So a PIN is only tried
// while there are two tries left, and the last one is for somebody who knows it.
bool Cellular::unlockSim()
{
    ModemHold hold;
    if (modem.getSimStatus() == SimStatus::SIM_READY)
    {
        return true;
    }
    if (simPin.length() == 0 || pinRefused)
    {
        Log.errorln(pinRefused ? "The SIM card refused its PIN." : "The SIM card wants a PIN.");
        return false;
    }
#ifdef TINY_GSM_MODEM_SIM7600
    String tries;
    const int left = ask("+SPIC", tries) ? hyphen::modem::pinTriesLeft(tries.c_str()) : -1;
    if (left == 0 || left == 1)
    {
        Log.errorln("The PIN of the SIM card isn't used, tries left: %d", left);
        pinRefused = true;
        return false;
    }
#endif
    modem.simUnlock(simPin.c_str());
    const SimStatus now = modem.getSimStatus();
    pinRefused = now == SimStatus::SIM_LOCKED; // and not when it just didn't answer
    return now == SimStatus::SIM_READY;
}

bool Cellular::setSimPin(const char *sPin)
{
    simPin = String(sPin);
    pinRefused = false;
    return !trying || reload(); // the connection is off: for the next time it is on
}
bool Cellular::setApn(const char *setApn)
{
    apn = String(setApn);
    return !trying || reload();
}

// Only when something is wrong. A connection that works says so itself, and a check every
// minute and a half costs about a megabyte a day.
bool Cellular::internetPathTest()
{
#ifdef CELLULAR_TEST_URL
    const char *host = CELLULAR_TEST_URL;
#ifdef CELLULAR_TEST_PORT
    const uint16_t port = CELLULAR_TEST_PORT;
#else
    const uint16_t port = 80;
#endif
#else
    const char *host = hyphen::own::text("broker");
    const uint16_t port = (uint16_t)hyphen::own::number("port");
#endif
    ModemHold hold;
    Client &other = getNewClient();
    if (other.connected())
    {
        return true; // somebody uses it just now, a download for example. That says enough
    }
    const unsigned long started = millis();
    const bool there = other.connect(host, port);
    other.stop();
    Log.noticeln("[diag] the server %s, asked for %l ms", there ? "can be reached" : "can't be reached",
                 millis() - started);
    return there;
}

bool Cellular::maintain()
{
    const bool there = isConnected();
    Log.infoln("[diag] cellular: connected=%d signal=%d", there, getSignalQuality());
    return there;
}

bool Cellular::reachable()
{
    if (!isConnected() || !internetPathTest())
    {
        return false;
    }
    // It answers, and after the fifth time in vain the modem may have its part in it.
    return ++inVain % 5 != 0;
}

void Cellular::serverReached()
{
    inVain = 0;
    ladder.works();
}

// others: there is WiFi too, so nobody has to wait here for minutes.
bool Cellular::recover(bool others)
{
    while (awake && trying)
    {
        hyphen::modem::State state;
        state.answers = answers();
        state.registered = state.answers && isRegistered();
        state.data = state.registered && isDataOpen();
        bool worked = false;
        switch (ladder.next(state, millis()))
        {
        case Step::NOTHING:
            Log.noticeln("[diag] recover: the modem is fine, the server isn't");
            return !others; // perhaps the other connection reaches it
        case Step::WAIT:
            if (others)
            {
                return false;
            }
            Log.noticeln("[diag] recover: waiting for the network to return");
            worked = waitRegistered(CELLULAR_SIGNAL_RETURN_MS);
            break;
        case Step::REOPEN:
            Log.noticeln("[diag] recover: opening the internet service again");
            worked = true;
            break;
        case Step::RADIO:
            if (others && !state.registered)
            {
                return false;
            }
            Log.noticeln("[diag] recover: switching the radio off and on");
            worked = restartRadio() && waitRegistered(others ? CELLULAR_SIGNAL_RETURN_MS : NETWORK_REGISTRATION_TIMEOUT_MS);
            break;
        case Step::ROUSE:
            worked = rouse();
            break;
        case Step::POWER:
            Log.noticeln("[diag] recover: switching the modem off and on");
            return false;
        }
        if (worked)
        {
            closeData();
            if (openData())
            {
                ladder.helped(millis());
                return true;
            }
        }
    }
    return false;
}

void Cellular::setClient()
{
    gsmClient.init(&modem, 0);
    secondaryGsmClient.init(&modem, 1);
}

void Cellular::restore()
{
    reload();
}
// Connect to the network
bool Cellular::connect()
{
    return waitRegistered(NETWORK_REGISTRATION_TIMEOUT_MS) && openData();
}

bool Cellular::ask(const char *command, String &answer, uint32_t timeoutMs)
{
    ModemHold hold;
    answer = "";
    modem.sendAT(command);
    return modem.waitResponse(timeoutMs, answer) == 1;
}

// On 4G the one counts, on 2G and 3G the other.
bool Cellular::isRegistered()
{
    String answer;
    return (ask("+CEREG?", answer) && hyphen::modem::registered(hyphen::modem::registration(answer.c_str()))) ||
           (ask("+CGREG?", answer) && hyphen::modem::registered(hyphen::modem::registration(answer.c_str())));
}

bool Cellular::waitRegistered(unsigned long timeoutMs)
{
    const unsigned long started = millis();
    unsigned long said = started;
    while (awake && trying)
    {
        if (isRegistered())
        {
            Log.noticeln("[diag] the network took the modem after %l ms", millis() - started);
            return true;
        }
        if (millis() - started >= timeoutMs)
        {
            break;
        }
        if (millis() - said >= 15000)
        {
            said = millis();
            Log.noticeln("[diag] looking for a network for %l ms, signal=%d", said - started, getSignalQuality());
        }
        coreDelay(1000);
    }
    Log.errorln("No network took the modem. Check the APN, the SIM card and the antenna.");
    return false;
}

#ifdef TINY_GSM_MODEM_SIM7600
bool Cellular::isDataOpen()
{
    String answer;
    return ask("+NETOPEN?", answer) && hyphen::modem::dataOpen(answer.c_str());
}

// What the library does for this is left out on purpose. It writes the APN only after the
// modem was registered, and it makes the modem wait 75 seconds before it sends a lost
// packet again.
bool Cellular::openData()
{
    ModemHold hold;
    if (!isDataOpen())
    {
        String answer;
        char command[64];
        ask("E0", answer); // it repeats every question after it restarted by itself
        ask("+CIPMODE=0", answer);
        ask("+CIPSENDMODE=0", answer);
        // tries, delay, -, errors as numbers, header +RECEIVE, -, earliest resend
        snprintf(command, sizeof(command), "+CIPCCFG=10,0,0,0,1,0,%lu", (unsigned long)CELLULAR_TCP_RESEND_MS);
        ask(command, answer);
        ask("+CIPTIMEOUT=75000,15000,15000", answer);
        modem.sendAT("+NETOPEN");
        if (modem.waitResponse(75000L, GF(AT_NL "+NETOPEN:")) != 1 ||
            modem.stream.readStringUntil('\n').toInt() != 0)
        {
            Log.errorln("The internet service of the modem doesn't open.");
            return false;
        }
        sslClient.over();
        secondarySslClient.over();
    }
    setClient();
    connected = true;
    return true;
}

void Cellular::closeData()
{
    connected = false;
    if (!awake || !answers())
    {
        return;
    }
    ModemHold hold;
    modem.sendAT("+NETCLOSE");
    if (modem.waitResponse(20000L, GF(AT_NL "+NETCLOSE:")) == 1)
    {
        modem.stream.readStringUntil('\n');
        modem.waitResponse(200L); // an ERROR follows when it was closed already
    }
}
#else
bool Cellular::isDataOpen()
{
    ModemHold hold;
    return modem.isGprsConnected();
}
bool Cellular::openData()
{
    ModemHold hold;
    if (!modem.gprsConnect(apn.c_str(), gprsUser, gprsPass))
    {
        return false;
    }
    setClient();
    connected = true;
    return true;
}
void Cellular::closeData()
{
    connected = false;
    if (awake)
    {
        ModemHold hold;
        modem.gprsDisconnect();
    }
}
#endif

// Disconnect from the network
void Cellular::disconnect()
{
    closeData();
}

// Clear GPRS credentials
bool Cellular::clearCredentials()
{
    closeData();
    return !isDataOpen();
}

// Registered is not enough: after a break the modem is registered again and its internet
// service stays closed.
bool Cellular::isConnected()
{
    if (!awake)
    {
        return false;
    }
    ModemHold hold(ASK_WAIT_MS);
    if (hold)
    {
        connected = isDataOpen() && isRegistered();
    }
    return connected;
}

// Get the active SIM type
SimType Cellular::getActiveSim()
{
    return activeSim;
}

// Set the active SIM type
void Cellular::setActiveSim(SimType simType)
{
    activeSim = simType;
}

// Keep the cellular connection alive using FreeRTOS
bool Cellular::keepAlive(uint8_t seconds)
{
#ifndef HYPHEN_THREADED
    // Create a FreeRTOS task for keep-alive functionality
    keepAliveInterval = seconds; // Set the interval delay
    if (keepAliveHandle == NULL)
    {
        xTaskCreatePinnedToCore(keepAliveTask, "KeepAliveTask", 4096, this, 1, &keepAliveHandle, 1);
    }
#endif
    return true;
}

// Enable GPS functionality
bool Cellular::enableGPS()
{
    ModemHold hold(ASK_WAIT_MS);
    if (!hold || !powerOn || closing || (!awake && !modem.testAT(300U)))
    {
        return false; // later
    }
    // Asked every time, because a modem that restarted by itself has it off again.
    String answer;
    if (!ask("+CGPS?", answer))
    {
        return false;
    }
    heardAt = millis();
    awake = true;
    return answer.indexOf("+CGPS: 1") >= 0 || modem.enableGPS(); // on twice is an error
}

// Disable GPS functionality
bool Cellular::disableGPS()
{
    ModemHold hold(5000);
    if (!powerOn || closing)
    {
        return true;
    }
    String answer;
    if (!hold || !ask("+CGPS?", answer))
    {
        return false;
    }
    return answer.indexOf("+CGPS: 0") >= 0 || modem.disableGPS(); // off twice is an error
}

/**
 * @brief Switches GPS off again, and the modem too when it was only on for that
 *
 * @return false when somebody else is talking to the modem. Then try again later.
 */
bool Cellular::stopGPS()
{
    ModemHold hold(ASK_WAIT_MS);
    if (!hold)
    {
        return false;
    }
    if (!powerOn || closing)
    {
        return true;
    }
    return inUse ? disableGPS() : off();
}

// Set up the network mode for LTE/GSM
bool Cellular::setupNetwork()
{
    /**
 * SIMCOM 7600 Series Network Modes:
 * 2 – Automatic
13 – GSM Only
14 – WCDMA Only
38 – LTE Only
59 – TDS-CDMA Only
9 – CDMA Only
10 – EVDO Only
19 – GSM+WCDMA Only
22 – CDMA+EVDO Only
48 – Any but LTE
60 – GSM+TDSCDMA Only
63 – GSM+WCDMA+TDSCDMA Only
67 – CDMA+EVDO+GSM+WCDMA+TDSCDMA Only
39 – GSM+WCDMA+LTE Only
51 – GSM+LTE Only
54 – WCDMA+LTE Only
 *
 */
    ModemHold hold;
    bool changed = false;
    const int16_t mode = modem.getNetworkMode();
    if (mode > 0 && mode != NETWORK_MODE)
    {
        changed = modem.setNetworkMode(NETWORK_MODE);
    }
#ifdef TINY_GSM_MODEM_SIM7600
    // 4G asks for the APN while it registers. With a wrong one the network refuses, and
    // the modem falls back to 2G after a minute and a half. The modem remembers it, so
    // this is only needed the first time and after a change.
    String answer;
    char known[101];
    if (ask("+CGDCONT?", answer, 3000) &&
        (!hyphen::modem::apn(answer.c_str(), 1, known, sizeof(known)) || !apn.equalsIgnoreCase(known)))
    {
        modem.sendAT(GF("+CGDCONT=1,\"IP\",\""), apn, '"');
        changed = modem.waitResponse() == 1 || changed;
        Log.noticeln("The APN of the modem is now %s", apn.c_str());
    }
#endif
    return !changed || restartRadio();
}

bool Cellular::restartRadio()
{
    ModemHold hold;
    if (!setFunctionality(4))
    {
        return false;
    }
    coreDelay(1000);
    return setFunctionality(1);
}

// What never changes is asked once. The heartbeat asks for it every time.
String Cellular::once(String &kept, String (Cellular::*read)(), bool (*right)(const char *))
{
    ModemHold hold(ASK_WAIT_MS);
    if (!hold)
    {
        return String();
    }
    if (kept.length() == 0 && awake)
    {
        const String said = (this->*read)();
        if (right(said.c_str()))
        {
            kept = said;
        }
    }
    return kept;
}

String Cellular::getModemInfo()
{
    ModemHold hold(ASK_WAIT_MS);
    return hold && awake ? modem.getModemInfo() : String();
}

String Cellular::getModemModel()
{
    return once(model, &Cellular::readModel, hyphen::modem::isName);
}

String Cellular::getIMSI()
{
    return once(imsi, &Cellular::readImsi, hyphen::modem::isNumber);
}

String Cellular::getLocalIP()
{
    ModemHold hold(ASK_WAIT_MS);
    return hold && awake ? modem.getLocalIP() : String();
}

String Cellular::getIMEI()
{
    return once(imei, &Cellular::readImei, hyphen::modem::isNumber);
}

String Cellular::getOperator()
{
    ModemHold hold(ASK_WAIT_MS);
    return hold && awake ? modem.getOperator() : String();
}

int16_t Cellular::getNetworkMode()
{
    ModemHold hold(ASK_WAIT_MS);
    if (hold && awake)
    {
        lastMode = modem.getNetworkMode();
    }
    return lastMode;
}

String Cellular::getSimCCID()
{
    return once(ccid, &Cellular::readCcid, hyphen::modem::isNumber);
}

String Cellular::getProvider()
{
    ModemHold hold(ASK_WAIT_MS);
    return hold && awake ? modem.getProvider() : String();
}

float Cellular::getTemperature()
{
    ModemHold hold(ASK_WAIT_MS);
    if (hold && awake)
    {
        lastTemperature = modem.getTemperature();
    }
    return lastTemperature;
}

// 0 to 31, 99: unknown
int16_t Cellular::getSignalQuality()
{
    ModemHold hold(ASK_WAIT_MS);
    if (hold && awake)
    {
        lastSignal = modem.getSignalQuality();
    }
    return awake ? lastSignal : 99;
}
