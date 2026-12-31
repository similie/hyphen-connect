#ifndef processor_h
#define processor_h

#include <Arduino.h>
#include "functional"
#include <ArduinoLog.h>
// What a look at the connection found.
enum class Health
{
    GOOD,
    RECONNECT, // the network is there, the session with the server is not
    REBUILD,   // the network itself is gone, start from the beginning
};

class Processor
{
public:
    virtual bool connect() = 0;
    virtual void disconnect() = 0;
    virtual bool isConnected() = 0;
    virtual bool init() = 0;
    virtual void loop() = 0;
    virtual bool ready() = 0;
    virtual bool maintain() = 0;
    // Looks at the connection without repairing it, so that the repair can run in
    // the background. maintain() looks and repairs.
    virtual Health check() { return maintain() ? Health::GOOD : Health::REBUILD; }
    virtual bool publish(const char *topic, const char *payload) = 0;
    virtual bool publish(const char *topic, uint8_t *buf, size_t) = 0;
    // True only when the broker confirmed that it has the message.
    virtual bool publishConfirmed(const char *topic, uint8_t *buf, size_t length)
    {
        return publish(topic, buf, length);
    }
    virtual bool subscribe(const char *topic, std::function<void(const char *, const char *)> callback) = 0;
    virtual bool unsubscribe(const char *topic) = 0;
};

#endif