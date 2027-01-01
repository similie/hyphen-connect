#include "HyphenRunner.h"
#include "HyphenConnect.h"
#include "Backoff.h"

// Reconnect backoff bounds. Attempts are unlimited (a field device must keep
// trying), but the delay between them grows exponentially from BASE up to MAX so
// an outage doesn't become a reconnect storm against the broker/modem.
#ifndef HYPHEN_RECONNECT_BACKOFF_BASE_MS
#define HYPHEN_RECONNECT_BACKOFF_BASE_MS 500
#endif
#ifndef HYPHEN_RECONNECT_BACKOFF_MAX_MS
#define HYPHEN_RECONNECT_BACKOFF_MAX_MS 30000
#endif

using hyphen::keeper::Step;

HyphenRunner &HyphenRunner::get()
{
    static HyphenRunner inst;
    return inst;
}

HyphenRunner::HyphenRunner()
{
}

void HyphenRunner::begin(HyphenConnect *hc)
{
    hyphen = hc;
    hyphen->processor.keepTrying(true);
    hyphen->connection.keepTrying(true);
    if (keeper.want())
    {
        startTask();
    }
}

bool HyphenRunner::end()
{
    if (hyphen != nullptr)
    {
        hyphen->processor.keepTrying(false);
        hyphen->connection.keepTrying(false);
    }
    return keeper.drop();
}

bool HyphenRunner::ready()
{
    return hyphen != nullptr && hyphen->connectedOn && keeper.ready();
}

bool HyphenRunner::settle(unsigned long timeoutMs)
{
    const unsigned long started = millis();
    while (keeper.working())
    {
        if (millis() - started >= timeoutMs)
        {
            return false;
        }
        coreDelay(20);
    }
    return true;
}

/**
 * The main loop's part: send, receive, and notice when something is wrong. The
 * repair is the task's part. One attempt to reach a server that doesn't answer
 * takes up to two minutes, and there are several in a row; done here, the device
 * would measure nothing in all that time.
 */
void HyphenRunner::loop()
{
    if (!ready() || hyphen->isPaused())
    {
        return;
    }
    const Health health = hyphen->manager.check();
    if (health == Health::GOOD)
    {
        return;
    }
    // Even a lost network is worth a repair first: the modem finds it again by itself.
    if (keeper.broken(true))
    {
        Log.infoln(F("[Runner] the connection is broken, repairing it in the background"));
        startTask();
    }
}

void HyphenRunner::startTask()
{
    const BaseType_t created = xTaskCreatePinnedToCore(taskEntry,
                                                       "HyphenRunner",
                                                       allocatedStack / sizeof(StackType_t),
                                                       this,
                                                       tskIDLE_PRIORITY + 1,
                                                       nullptr,
                                                       0);
    if (created != pdPASS)
    {
        // Too little memory for a task. Late is better than never.
        Log.errorln(F("[Runner] no memory for the task, connecting in the main loop"));
        work();
    }
}

void HyphenRunner::taskEntry(void *pv)
{
    static_cast<HyphenRunner *>(pv)->work();
    vTaskDelete(NULL);
}

void HyphenRunner::work()
{
    for (;;)
    {
        const Step step = keeper.next();
        bool worked = true;
        switch (step)
        {
        case Step::REPAIR:
            worked = repair();
            break;
        case Step::CONNECT:
            worked = bringUp();
            break;
        case Step::TEAR_DOWN:
            tearDown();
            break;
        case Step::END:
            // from here on the connection belongs to the main loop
            return;
        }
        keeper.done(step, worked);
    }
}

bool HyphenRunner::repair()
{
    const unsigned long started = millis();
    if (!hyphen->connection.isConnected() && !hyphen->connection.recover())
    {
        return false;
    }
    if (!hyphen->manager.maintain())
    {
        return false;
    }
    isUp(started);
    return true;
}

void HyphenRunner::waitBeforeRetry(const char *what)
{
    unsigned long left = hyphen::backoff::delayMs(
        hyphen->getConnectAttempts(), HYPHEN_RECONNECT_BACKOFF_BASE_MS,
        HYPHEN_RECONNECT_BACKOFF_MAX_MS);
    Log.infoln(F("[Runner] %s failed, retry in %lu ms"), what, left);
    while (left > 0 && keeper.wanted())
    {
        const unsigned long part = left < 100 ? left : 100;
        coreDelay(part);
        left -= part;
    }
    hyphen->incrementConnectAttempts();
}

// Goes on until it is connected, or until nobody wants it any more.
bool HyphenRunner::bringUp()
{
    const unsigned long started = millis();
    while (keeper.wanted() && !hyphen->manager.isConnected())
    {
        hyphen->incrementConnectAttempts();
        while (keeper.wanted() && !hyphen->connection.isConnected() && !hyphen->connection.init())
        {
            waitBeforeRetry("connection::init()");
        }
        coreDelay(500);
        while (keeper.wanted() && hyphen->connection.isConnected() && !hyphen->manager.init(sendRegistration))
        {
            waitBeforeRetry("manager::init()");
            if (!hyphen->connection.reachable() && !hyphen->connection.recover())
            {
                hyphen->connection.off();
                break;
            }
        }
    }
    if (!keeper.wanted())
    {
        return false;
    }
    hyphen->resetConnectAttempts();
#ifndef HYPHEN_REREGISTER_ON_RECONNECT
    // Default: the cloud catalog manifest is published once on first connect
    // and not resent on reconnect. Define HYPHEN_REREGISTER_ON_RECONNECT to
    // re-publish it every time the device re-establishes its MQTT session.
    sendRegistration = false;
#endif
    isUp(started);
    return true;
}

void HyphenRunner::isUp(unsigned long since)
{
    Log.noticeln("[diag] connection established in %lu ms (heap=%u, stack left=%u)",
                 millis() - since, (unsigned)ESP.getFreeHeap(), (unsigned)uxTaskGetStackHighWaterMark(NULL));
    hyphen->manager.setLastAlive();
    hyphen->connection.serverReached();
}

void HyphenRunner::tearDown()
{
    if (keeper.wanted() && hyphen->connection.looksAfterItself() && hyphen->connection.isConnected())
    {
        // The network works, so it is the server. Switching the modem off doesn't help that.
        Log.warningln("[diag] the server doesn't answer, the network stays (attempts=%u)", hyphen->getConnectAttempts());
        hyphen->processor.disconnect();
        return;
    }
    Log.warningln("[diag] tearing down + power-cycling (attempts=%u heap=%u)",
                  hyphen->getConnectAttempts(), (unsigned)ESP.getFreeHeap());
    hyphen->processor.disconnect();
    hyphen->connection.disconnect();
    hyphen->connection.off();
    coreDelay(500);
}
