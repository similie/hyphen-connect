#include "processors/SecureMQTTProcessor.h"

SecureMQTTProcessor::SecureMQTTProcessor(Connection &connection)
    : connection(connection)
{
}

/**
 * @brief initialize the MQTT processor and the wireless connection
 *
 * @return true - if connected to the network
 */
bool SecureMQTTProcessor::init()
{
    initialized = false;
    // health.on();
    if (!connection.isConnected())
    {
        return false;
    }
    // wait a tick for the network to be ready
    return connectServer();
}

bool SecureMQTTProcessor::ready()
{
    return initialized && isConnected();
}

bool SecureMQTTProcessor::attachClients()
{
#ifndef INSECURE_MQTT
    secureClient = &connection.secureClient();
    if (secureClient == nullptr)
    {
        Log.errorln("Secure client is set to null.");
        return false;
    }

    if (!loadCertificates())
    {
        Log.errorln("Failed to load certificates.");
        return false;
    }
#else
    client = &connection.getClient();
    if (client == nullptr)
    {
        Log.errorln("Secure client is set to null.");
        return false;
    }
#endif
    return true;
}

bool SecureMQTTProcessor::attachServer()

{
#ifndef INSECURE_MQTT
    if (secureClient == nullptr)
    {
        Log.errorln("Secure client is set to null.");
        return false;
    }
#else
    if (client == nullptr)
    {
        Log.errorln("Client is set to null.");
        return false;
    }
#endif
    // sslClient.validate(MQTT_IOT_ENDPOINT, MQTT_IOT_PORT);
    mqttClient
        .setServer(MQTT_IOT_ENDPOINT, MQTT_IOT_PORT)
#ifndef INSECURE_MQTT
        .setClient(watched.watch(*secureClient))
#else
        .setClient(watched.watch(*client))
#endif
        .setKeepAlive(KEEP_ALIVE)

        .setCallback([this](char *topic, byte *payload, unsigned int length)
                     { mqttCallback(topic, payload, length); });
    ;
    return true;
}

/**
 * @brief setup the connection to the MQTT server
 *
 * @return true - when the connection is established
 */
bool SecureMQTTProcessor::connectServer()
{
    Log.noticeln("Connecting to MQTT server...");
    if (!attachClients())
    {
        return false;
    }
    Log.noticeln("CLients attached...");
    if (!attachServer())
    {
        return false;
    }

    Log.noticeln("Server Attached...");

    return connect();
}

bool SecureMQTTProcessor::cleanupDisconnect()
{
    Log.errorln("Connection is not established.");
    stop();
    return false;
}

Health SecureMQTTProcessor::check()
{
    if (!connection.maintain())
    {
        Log.warningln("[diag] maintain: transport down -> rebuild (heap=%u)", (unsigned)ESP.getFreeHeap());
        return Health::REBUILD;
    }
    MQTTConnected = mqttClient.connected();
    if (MQTTConnected)
    {
        Log.infoln("[diag] maintain: healthy (heap=%u)", (unsigned)ESP.getFreeHeap());
        return Health::GOOD;
    }
    Log.warningln("[diag] maintain: MQTT socket down -> reconnect (heap=%u)", (unsigned)ESP.getFreeHeap());
    return Health::RECONNECT;
}

bool SecureMQTTProcessor::runMaintenance()
{
    const Health health = check();
    return health == Health::GOOD || (health == Health::RECONNECT && reconnect());
}

bool SecureMQTTProcessor::maintain()
{
    maintenanceEvent = true;
    // if during this execution the loop is called, we will wait for it to finish
    Log.noticeln("Starting maintenance... %d %d", loopEvent, processing);
    bool mainained = runMaintenance();
    maintenanceEvent = false;
    return mainained;
}

bool SecureMQTTProcessor::loopNotReady()
{
    return !MQTTConnected;
}

/**
 * @brief runs on the loop and maintains the connection.
 * your main loop should not contain any blocking code
 */
void SecureMQTTProcessor::loop()
{
    if (loopNotReady())
    {
        return;
    }
    loopEvent = true;
    // PubSubClient::loop() returns false the moment it detects the socket has
    // dropped; surface that as a lost connection so the manager rebuilds promptly
    // instead of waiting for the next keep-alive tick.
    if (!mqttClient.loop())
    {
        MQTTConnected = false;
        Log.warningln("[diag] mqtt loop detected dropped connection (heap=%u)", (unsigned)ESP.getFreeHeap());
    }
    loopEvent = false;
}

bool SecureMQTTProcessor::attachCertificates()
{
#ifndef INSECURE_MQTT
    for (u_int8_t i = 0; i < CERT_LENGTH; i++)
    {
        if (certificateLengths[i] == 0)
        {
            Log.errorln("Certificate is empty");
            return false;
        }
        const char *certContentC = certificates[i];
        switch (i)
        {
        case cachedCertificates::CA:
            secureClient->setCACert(certContentC);
            break;
        case cachedCertificates::DeviceCertificate:
            secureClient->setCertificate(certContentC);
            break;
        case cachedCertificates::DevicePrivateKey:
            secureClient->setPrivateKey(certContentC);
            break;
        default:
            break;
        }
    }
#endif
    return true;
}

/**
 * @brief loads the certificates from the secure MQTT connection
 *
 * @return true - all certificates are loaded
 */
bool SecureMQTTProcessor::loadCertificates()
{
    if (certsCached)
    {
        return attachCertificates();
    }
    size_t ca_len = _binary_src_certs_root_ca_pem_end - _binary_src_certs_root_ca_pem_start;
    size_t crt_len = _binary_src_certs_device_cert_pem_end - _binary_src_certs_device_cert_pem_start;
    size_t key_len = _binary_src_certs_private_key_pem_end - _binary_src_certs_private_key_pem_start;

    Log.noticeln("DEBUG: embedded lengths – ca=%u crt=%u key=%u",
                 (unsigned)ca_len, (unsigned)crt_len, (unsigned)key_len);

    if (ca_len && crt_len && key_len)
    {
        certificates[CA] = (const char *)_binary_src_certs_root_ca_pem_start;
        certificates[DeviceCertificate] = (const char *)_binary_src_certs_device_cert_pem_start;
        certificates[DevicePrivateKey] = (const char *)_binary_src_certs_private_key_pem_start;

        certificateLengths[CA] = ca_len;
        certificateLengths[DeviceCertificate] = crt_len;
        certificateLengths[DevicePrivateKey] = key_len;

        certsCached = true;
        Log.noticeln("✅ Loaded embedded certificates from flash.");
        return attachCertificates();
    }

    if (!fm.start())
    {
        Log.errorln("Failed to initialize SPIFFS");
        return false;
    }
    coreDelay(200);
    // Load Root CA
#ifdef MQTT_CA_CERTIFICATE
    String caContent = String(MQTT_CA_CERTIFICATE);
#else
    String caContent = fm.loadFileContents(MQTT_CA_CERTIFICATE_NAME);
#endif

    if (caContent.isEmpty())
    {
        Log.errorln("CA file is empty");
        return false;
    }
    // Keep the PEM data alive for the lifetime of the processor. caContent is a
    // local String; pointing certificates[] at its c_str() would dangle once
    // this function returns.
    certStorage[CA] = caContent;
    certificates[CA] = certStorage[CA].c_str();
    certificateLengths[CA] = certStorage[CA].length();
    Log.noticeln("Loaded CA certificate:");
    Log.noticeln(caContent.substring(0, 20).c_str());
#ifdef MQTT_DEVICE_CERTIFICATE
    String certContent = String(MQTT_DEVICE_CERTIFICATE);
#else
    String certContent = fm.loadFileContents(MQTT_DEVICE_CERTIFICATE_NAME);
#endif
    if (certContent.isEmpty())
    {
        Log.errorln("Device certificate file is empty");
        return false;
    }

    certStorage[DeviceCertificate] = certContent;
    certificates[DeviceCertificate] = certStorage[DeviceCertificate].c_str();
    certificateLengths[DeviceCertificate] = certStorage[DeviceCertificate].length();
    Log.noticeln("Loaded device certificate:");
    Log.noticeln(certContent.substring(0, 20).c_str());
#ifdef MQTT_DEVICE_PRIVATE_KEY
    String keyContent = String(MQTT_DEVICE_PRIVATE_KEY);
#else
    String keyContent = fm.loadFileContents(MQTT_DEVICE_PRIVATE_KEY_NAME);
#endif

    if (keyContent.isEmpty())
    {
        Log.errorln("Private key file is empty");
        return false;
    }
    certStorage[DevicePrivateKey] = keyContent;
    certificates[DevicePrivateKey] = certStorage[DevicePrivateKey].c_str();
    certificateLengths[DevicePrivateKey] = certStorage[DevicePrivateKey].length();
    Log.noticeln("Loaded private key:");
    Log.noticeln(keyContent.substring(0, 20).c_str());
    fm.end();
    certsCached = true;
    return attachCertificates();
}

/**
 * @brief if the normal connection effort fails after a number of tries,
 * let's do a hard disconnect and restart the connection
 * @return true if successful, false otherwise
 */

void SecureMQTTProcessor::restartSSL()
{
    Log.noticeln("Restarting SSL connection...");
#ifndef INSECURE_MQTT
    if (secureClient == nullptr)
    {
        Log.noticeln("Secure client is null");
        return;
    }
    secureClient = nullptr;
#else
    if (client == nullptr)
    {
        Log.noticeln("Client is null");
        return;
    }
    client = nullptr;
#endif
}

bool SecureMQTTProcessor::connect()
{
    connectCount++;
    return setupSecureConnection();
}

/**
 * @brief connects to the MQTT server using the client id
 * @return true - if the connection is successful
 */
bool SecureMQTTProcessor::setupSecureConnection()
{
    Log.notice("Setting up IoT connection... ");
    Log.noticeln(CLIENT_ID);
    uint8_t i = 0;
    for (; i < MAX_CONNECTION_ATTEMPTS; i++)
    {
        if (!trying || !connection.isConnected())
        {
            return false;
        }

#ifndef INSECURE_MQTT
        if (mqttClient.connect(CLIENT_ID, nullptr, nullptr, // no username/password
                               nullptr,                     // no will
                               QOS_MQTT, false, nullptr,
                               /* cleanSession: */ false))
        {
            break;
        }
#else
        if (mqttClient.connect(CLIENT_ID, String(MQTT_USERNAME).c_str(), String(MQTT_PASSWORD).c_str(), // no username/password
                               nullptr,                                                                 // no will
                               0, false, nullptr,
                               /* cleanSession: */ false))
        {
            break;
        }
#endif

        Log.errorln("Failed to connect to IoT Core.");
        coreDelay(500);
    }
    MQTTConnected = mqttClient.connected();
    Log.noticeln("MQTT Connected: %d %s", i, String(MQTTConnected).c_str());
    if (i >= MAX_CONNECTION_ATTEMPTS && !MQTTConnected)
    {
        if (connectCount >= restorationAttempts)
        {
            Log.errorln("Restoring IoT certificates connection.");
            connectCount = 0;
            certsCached = false;
            disconnect();
            connection.disconnect();
        }

        return false;
    }
    Log.noticeln("Verifing Connection to Secure MQTT Network.");
    if (MQTTConnected)
    {
        subscribeToTopics();
        Log.noticeln("Connected to IoT Core.");
        light.startBreathing();
        connectCount = 0;
    }
    Log.noticeln("MQTT initialized");
    initialized = true;
    return MQTTConnected;
}
/**
 * @brief attempts to reconnect to the MQTT server and the network connection
 */
bool SecureMQTTProcessor::reconnect()
{
    Log.noticeln("Reconnecting to IoT Core...");
    stop();
    coreDelay(500);
    return init();
}

void SecureMQTTProcessor::stop()
{
    Log.noticeln("Disconnecting from MQTT server...");
    MQTTConnected = false;
    light.endBreathing();
    mqttClient.disconnect();
}

/**
 * @brief Disconnects the MQTT client and the network connection
 */
void SecureMQTTProcessor::disconnect()
{
    // health.off();
    stop();
}
/**
 * @brief checks if the MQTT client is connected
 * @return true - if the MQTT client is connected
 */
bool SecureMQTTProcessor::isConnected()
{
    if (!MQTTConnected)
    {
        return false;
    }
    MQTTConnected = mqttClient.connected();
    return MQTTConnected;
}

bool SecureMQTTProcessor::onDisconnect()
{
    stop();
    return false;
}

bool SecureMQTTProcessor::waitForMaintenance()
{
    unsigned long startMillis = millis();
    const unsigned long timeout = 10000; // 10 seconds timeout
    while (maintenanceEvent || loopEvent)
    {
        coreDelay(10);
        if (millis() - startMillis > timeout)
        {
            Log.errorln("Maintenance wait timed out.");
            return false; // Timeout reached
        }
    }
    return true; // Maintenance completed
}

bool SecureMQTTProcessor::preProcesss()
{
    processing = true;
    if (!isConnected())
    {
        processing = false;
        return onDisconnect();
    }
    return true;
}

/**
 * @brief push a message to the MQTT server using a topic and a payload
 *
 * @param const char * topic
 * @param const char * payload
 * @return true - if successful
 */
bool SecureMQTTProcessor::publish(const char *topic, const char *payload)
{
    if (!preProcesss())
    {
        return false;
    }
    bool published = mqttClient.publish(topic, payload);
    processing = false;
    return published;
}

bool SecureMQTTProcessor::publish(const char *topic, uint8_t *buf, size_t length)
{
    if (!preProcesss())
    {
        return false;
    }
    bool published = mqttClient.publish(topic, buf, length);
    processing = false;
    return published;
}

/**
 * @brief push a message and wait until the broker confirms it (QoS 1)
 *
 * publish() returns true once the network took the message, and on a connection
 * that died unnoticed it goes on doing so for minutes. This only returns true for
 * a message that arrived. Without an answer the connection is closed, so that the
 * next loop() builds a new one. The message may have arrived all the same: send it
 * again with the same id, so that the server can tell.
 *
 * @return true - if the broker has the message
 */
bool SecureMQTTProcessor::publishConfirmed(const char *topic, uint8_t *buf, size_t length)
{
    if (loopEvent)
    {
        // Called while a message is being handled. Reading on here would overwrite it.
        return publish(topic, buf, length);
    }
    if (!preProcesss())
    {
        return false;
    }
    const uint32_t before = watched.count();
    const bool sent = mqttClient.publish(topic, buf, length, MQTT_QOS1, false);
    const unsigned long started = millis();
    bool alive = sent;
    while (alive && watched.count() == before && millis() - started < MQTT_RECEIPT_TIMEOUT_MS)
    {
        loopEvent = true;
        alive = mqttClient.loop();
        loopEvent = false;
        coreDelay(10);
    }
    processing = false;
    const bool confirmed = sent && watched.count() != before;
    if (sent && !confirmed)
    {
        Log.warningln("[diag] no receipt after %lu ms, closing the connection", millis() - started);
        stop();
    }
    return confirmed;
}

/**
 * @brief subscribes to a topic on the MQTT server
 *
 * @param const char *topic topic
 * @return true - if successful
 */
bool SecureMQTTProcessor::subscribeToTopic(const char *topic)
{
    Log.notice(F("SUBSCRIBING TO: %s" CR), topic);
    return mqttClient.subscribe(topic);
}

/**
 * @brief subscribes to a topic on the MQTT server
 *
 * @param const char *topic topic
 * @return true - if successful
 */
bool SecureMQTTProcessor::unsubscribeToTopic(const char *topic)
{
    Log.notice(F("UNSUBSCRIBING TO: %s" CR), topic);
    return mqttClient.unsubscribe(topic);
}

/**
 * @brief on disconnect, we find that the topics will need to be re-subscribed to, this method
 * will iterate through previously subscribed topics and re-subscribe to them.
 */
void SecureMQTTProcessor::subscribeToTopics()
{
    CommunicationRegistry::getInstance().iterateCallbacks([this](const char *topic)
                                                          { subscribeToTopic(topic); });
}

/**
 * @brief subscribes to a topic and registers a callback function that will be called when the topic is published to.
 *
 * @param const char * topic
 * @param std::function<void(const char *, const char *)> callback callback
 * @return true - if successful
 */
bool SecureMQTTProcessor::subscribe(const char *topic, std::function<void(const char *, const char *)> callback)
{
    if (!CommunicationRegistry::getInstance().hasCallback(topic))
    {
        CommunicationRegistry::getInstance().registerCallback(topic, callback);
    }
    // CommunicationRegistry::getInstance().registerCallback(topic, callback);
    return subscribeToTopic(topic);
}

bool SecureMQTTProcessor::unsubscribe(const char *topic)
{
    if (CommunicationRegistry::getInstance().hasCallback(topic))
    {
        CommunicationRegistry::getInstance().unregisterCallback(topic);
        return unsubscribeToTopic(topic);
    }
    return false;
}

/**
 * @brief all subscribed topics are returned to this callback. It manages what functions are called
 *
 * @param char *topic
 * @param byte *payload
 * @param unsigned int  length
 */
void SecureMQTTProcessor::mqttCallback(char *topic, byte *payload, unsigned int length)
{
    // Reserve once instead of growing char-by-char: every inbound cloud message
    // ran ~log2(len) reallocations, churning the heap. length is bounded by
    // MQTT_MAX_PACKET_SIZE, so a single up-front allocation is cheap and safe.
    String message;
    message.reserve(length);
    for (unsigned int i = 0; i < length; i++)
    {
        char c = (char)payload[i];
        message += c;
    }
    Serial.println("MQTT Callback: " + String(topic) + " " + message);
    CommunicationRegistry::getInstance().triggerCallbacks(topic, message.c_str());
}