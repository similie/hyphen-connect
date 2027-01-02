#include "HyphenConnect.h"
#include <algorithm>

#ifdef HYPHEN_THREADED
#include "HyphenRunner.h"
#endif

HyphenConnect::HyphenConnect(ConnectionType mode)
    : connection(mode),
      processor(connection),
      manager(processor)
{
}

void HyphenConnect::staMode()
{
    if (hyphen::own::number("ap"))
    {
        WiFiConnection &wifi = (WiFiConnection &)connection.getConnection(ConnectionClass::WIFI);
        wifi.on();
    }
}

void HyphenConnect::staModeOff()
{
    if (hyphen::own::number("ap"))
    {
        WiFiConnection &wifi = (WiFiConnection &)connection.getConnection(ConnectionClass::WIFI);
        wifi.off();
    }
}

bool HyphenConnect::connectionOn()
{
    connectedOn = true;
#ifdef HYPHEN_THREADED
    runner.begin(this);
#else
    return manager.init();
#endif
    staMode();
    return true;
}
bool HyphenConnect::connectionOff()
{
    disconnect();
#ifdef HYPHEN_THREADED
    // this way the next time we do not send the registration event
    runner.noRegistration();
    if (!runner.settle(0))
    {
        // The background task is in the middle of an attempt. It switches the
        // radio off itself when that is over.
        return true;
    }
#endif
    connection.off();
    staModeOff();
    return true;
}

bool HyphenConnect::pause()
{
    if (pauseProcessor)
    {
        return false;
    }
    pauseProcessor = true;
#ifdef HYPHEN_THREADED
    if (!runner.settle(PAUSE_WAIT_MS))
    {
        // It is being repaired just now, there is nothing to pause.
        pauseProcessor = false;
        return false;
    }
#endif
    processor.disconnect();
    return true;
}
bool HyphenConnect::resume()
{
    if (!pauseProcessor)
    {
        return false;
    }
    // Still paused while it connects, or the main loop would repair it meanwhile.
    const bool connected = processor.init();
    pauseProcessor = false;
    return connected;
}

bool HyphenConnect::setup(int logLevel, const char *softwareVersion)
{

    loggingLevel = logLevel;
    if (softwareVersion != nullptr)
    {
        manager.setSoftwareVersion(softwareVersion);
    }

    if (!initialSetup)
    {
        logger.start(logLevel);
        hyphen::own::Settings::get().begin();
        initialSetup = true;
    }

#ifdef HYPHEN_THREADED
    return connectionOn();
#endif

#ifndef HYPHEN_THREADED
    connectedOn = true;
    return manager.init();
#endif
}

GPSData HyphenConnect::getLocation()
{
    return connection.getLocation();
}

bool HyphenConnect::stopLocation()
{
    return connection.stopLocation();
}

void HyphenConnect::loop()
{

    if (!connectedOn)
    {
        return;
    }
    subscribeLate();
#ifdef HYPHEN_THREADED
    runner.loop();
#else
    // if our loop even returns true, we are done for this cycle
    if (manager.loop())
    {
        return;
    }
    // otherwise we attempt to restart the services
    disconnect();
    connectedOn = true;
    manager.init();
#endif
}

bool HyphenConnect::subscribe(const char *topic,
                              std::function<void(const char *, const char *)> cb)
{
    if (!usable())
    {
        // Remembered, and subscribed to as soon as the connection is there.
        CommunicationRegistry &topics = CommunicationRegistry::getInstance();
        if (!topics.hasCallback(topic))
        {
            topics.registerCallback(topic, cb);
        }
        if (std::find(lateTopics.begin(), lateTopics.end(), topic) == lateTopics.end())
        {
            lateTopics.push_back(topic);
        }
        return false;
    }
    return manager.subscribe(topic, cb);
}

// The background task subscribes to everything it knows when it connects. A topic
// that was added a moment later would be left out.
void HyphenConnect::subscribeLate()
{
    if (lateTopics.empty() || !usable())
    {
        return;
    }
    std::vector<std::string> topics;
    topics.swap(lateTopics);
    for (const std::string &topic : topics)
    {
        if (CommunicationRegistry::getInstance().hasCallback(topic))
        {
            manager.subscribe(topic.c_str(), nullptr); // the callback is known already
        }
    }
}

bool HyphenConnect::unsubscribe(const char *topic)
{
    if (!usable())
    {
        return CommunicationRegistry::getInstance().unregisterCallback(topic);
    }
    return manager.unsubscribe(topic);
}

bool HyphenConnect::publishTopic(const String &topic,
                                 const String &payload)
{
    if (!usable())
    {
        return false;
    }
    return manager.publishTopic(topic, payload);
}

bool HyphenConnect::publishTopic(const char *topic, uint8_t *buf, size_t length)
{
    if (!usable())
    {
        return false;
    }
    return manager.publishTopic(topic, buf, length);
}

bool HyphenConnect::publishConfirmed(const char *topic, uint8_t *buf, size_t length)
{
    if (!usable())
    {
        return false;
    }
    return manager.publishConfirmed(topic, buf, length);
}

void HyphenConnect::function(const char *name,
                             std::function<int(const char *)> fn)
{
    manager.function(name, fn);
}

bool HyphenConnect::ready()
{
    return usable() && processor.ready() && manager.ready();
}

// Whether the caller may use the connection now. While the background task brings
// it up or repairs it, everybody else keeps their hands off.
bool HyphenConnect::usable()
{
#ifdef HYPHEN_THREADED
    if (!runner.ready())
    {
        return false;
    }
#endif
    return connectedOn && !pauseProcessor;
}

void HyphenConnect::variable(const char *name, int *v) { manager.variable(name, v); }
void HyphenConnect::variable(const char *name, long *v) { manager.variable(name, v); }
void HyphenConnect::variable(const char *name, String *v) { manager.variable(name, v); }
void HyphenConnect::variable(const char *name, double *v) { manager.variable(name, v); }

bool HyphenConnect::isConnected()
{
    return usable() && manager.isConnected();
}

void HyphenConnect::disconnect()
{
    connectedOn = false;
#ifdef HYPHEN_THREADED
    if (runner.end() && !runner.settle(DISCONNECT_WAIT_MS))
    {
        return; // the background task switches it off when its attempt is over
    }
#endif
    processor.disconnect();
    connection.disconnect();
}
SecureClient &HyphenConnect::getSecureClient() { return connection.secureClient(); }
Client &HyphenConnect::getClient() { return connection.getClient(); }

SecureClient &HyphenConnect::newSecureClient() { return connection.getNewSecureClient(); }
Client &HyphenConnect::newClient() { return connection.getNewClient(); }
ConnectionClass HyphenConnect::getConnectionClass() { return connection.getClass(); }
Connection &HyphenConnect::getConnection() { return connection.connection(); }
SubscriptionManager &HyphenConnect::getSubscriptionManager() { return manager; }
ConnectionManager &HyphenConnect::getConnectionManager() { return connection; }

#ifdef HYPHEN_THREADED
bool HyphenConnect::threadCheckReady()
{
    unsigned long now = millis();
    if (now - threadCheck < THREAD_CHECK_INTERVAL)
    {
        return false;
    }
    threadCheck = now;
    return true;
}

#endif
