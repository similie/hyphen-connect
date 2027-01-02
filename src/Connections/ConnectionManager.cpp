#include "connections/ConnectionManager.h"

ConnectionManager::ConnectionManager(std::vector<std::unique_ptr<Connection>> conns, ConnectionType type)
    : connections(std::move(conns)), preferredType(type), currentConnection(nullptr)
{
}

#ifndef HYPHEN_NATIVE_TEST
ConnectionManager::ConnectionManager(ConnectionType type)
    : preferredType(type), currentConnection(nullptr)
{
    // Initialize connections based on preference
    switch (preferredType)
    {
    case ConnectionType::WIFI_PREFERRED:
        setWiFi();
        setCellular();
        break;
    case ConnectionType::CELLULAR_PREFERRED:
        setCellular();
        setWiFi();
        break;
    case ConnectionType::WIFI_ONLY:
        setWiFi();
        if (Cellular::leftOn())
        {
            leftOver = make_unique<Cellular>();
        }
        break;
    case ConnectionType::CELLULAR_ONLY:
        setCellular();
        break;
    }
}
#endif

ConnectionManager::~ConnectionManager()
{
    disconnect();
}

void ConnectionManager::restore()
{
    if (!currentConnection)
    {
        return;
    }

    return currentConnection->restore();
}

#ifndef HYPHEN_NATIVE_TEST
void ConnectionManager::setCellular()
{
    connections.push_back(make_unique<Cellular>());
}

void ConnectionManager::setWiFi()
{
    const char *ssid = hyphen::own::text("wifi_ssid");
    const char *password = hyphen::own::text("wifi_pass");
    if (ssid[0] != '\0' && password[0] != '\0')
    {
        connections.push_back(make_unique<WiFiConnection>(ssid, password));
    }
    else
    {
        connections.push_back(make_unique<WiFiConnection>());
    }
}
#endif

bool ConnectionManager::attemptConnection(Connection &conn)
{

    if (conn.init() && conn.isConnected())
    {
        currentConnection = &conn;
        for (auto &other : connections)
        {
            if (other.get() != &conn)
            {
                other->notNeeded();
            }
        }
        return true;
    }
    return false;
}

bool ConnectionManager::init()
{
    Log.noticeln("Initializing connections...");
    // Initialize all connections
    currentConnection = nullptr;
    if (leftOver)
    {
        leftOver->notNeeded();
    }
    return connect();
}

bool ConnectionManager::connect()
{
    Log.noticeln("Attempting to connect via connection manager...");
    if (currentConnection != nullptr && currentConnection->isConnected())
    {
        return true;
    }
    else if (currentConnection != nullptr && !currentConnection->isConnected())
    {
        Log.noticeln("Current connection is not connected. Attempting to reconnect...");
        if (recover())
        {
            return true;
        }
        currentConnection->disconnect();
        currentConnection->off(); // Power off the current connection
        if (currentConnection->init())
        {
            Log.noticeln("Re-initialized current connection.");
            return true;
        }
        disconnect();
        coreDelay(5000);
    }

    size_t numConnections = connections.size();
    Log.warningln("Failed to connect. Attempting all connections... %d", numConnections);
    // size_t currentIndex = 0;
    for (auto &conn : connections)
    {
        if (attemptConnection(*conn.get()))
        {
            return true;
        }
        conn->disconnect();
        conn->off();
        coreDelay(1000);
        Log.errorln("Failed to connect. Powering off and trying next connection...");
    }
    return false;
}

void ConnectionManager::disconnect()
{
    if (!currentConnection)
    {
        return;
    }
    currentConnection->disconnect();
    currentConnection->off(); // Power off the current connection
    currentConnection = nullptr;
}

bool ConnectionManager::isConnected()
{
    Connection *now = currentConnection;
    return now && now->isConnected();
}

bool ConnectionManager::on()
{
    // Power on all connections
    for (auto &conn : connections)
    {
        if (!conn->on())
        {
            return false;
        }
    }
    return true;
}

bool ConnectionManager::off()
{
    // Power off all connections
    for (auto &conn : connections)
    {
        if (!conn->off())
        {
            return false;
        }
    }
    return true;
}

bool ConnectionManager::keepAlive(uint8_t maxRetries)
{
    if (Connection *now = currentConnection)
    {
        return now->keepAlive(maxRetries);
    }
    return false;
}

bool ConnectionManager::reconnect()
{
    if (currentConnection && currentConnection->maintain())
    {
        Log.noticeln("Connection is still active.");
        return true;
    }
    disconnect();
    return connect();
}

bool ConnectionManager::maintain()
{
    Log.noticeln("Maintaining connection...");
    return currentConnection && currentConnection->maintain();
}

bool ConnectionManager::recover(bool)
{
    Connection *now = currentConnection;
    return now && now->recover(connections.size() > 1);
}

bool ConnectionManager::looksAfterItself()
{
    Connection *now = currentConnection;
    return now && now->looksAfterItself();
}

void ConnectionManager::serverReached()
{
    if (Connection *now = currentConnection)
    {
        now->serverReached();
    }
}

bool ConnectionManager::reachable()
{
    Connection *now = currentConnection;
    return now && now->reachable();
}

void ConnectionManager::keepTrying(bool on)
{
    for (auto &conn : connections)
    {
        conn->keepTrying(on);
    }
}

Client &ConnectionManager::getClient()
{
    if (Connection *now = currentConnection)
    {
        return now->getClient();
    }
    static NoOpClient dummy;
    return dummy;
}

SecureClient &ConnectionManager::secureClient()
{
    if (Connection *now = currentConnection)
    {
        return now->secureClient();
    }
    // No active connection (e.g. just after disconnect()): hand back an inert
    // client instead of dereferencing a null pointer.
    static NoOpSecureClient dummy;
    return dummy;
}

Client &ConnectionManager::getNewClient()
{
    if (Connection *now = currentConnection)
    {
        return now->getNewClient();
    }
    static NoOpClient dummy;
    return dummy;
}
SecureClient &ConnectionManager::getNewSecureClient()
{
    if (Connection *now = currentConnection)
    {
        return now->getNewSecureClient();
    }
    static NoOpSecureClient dummy;
    return dummy;
}

Connection &ConnectionManager::connection()
{
    if (Connection *now = currentConnection)
    {
        return now->connection();
    }
    return *this;
}

ConnectionClass ConnectionManager::getClass()
{
    if (Connection *now = currentConnection)
    {
        return now->getClass();
    }
    return ConnectionClass::NONE;
}

bool ConnectionManager::powerSave(bool on)
{
    if (Connection *now = currentConnection)
    {
        return now->powerSave(on);
    }
    return false;
}

bool ConnectionManager::getTime(struct tm &timeinfo, float &timezone)
{
    if (Connection *now = currentConnection)
    {
        return now->getTime(timeinfo, timezone);
    }
    return false;
}

#ifndef HYPHEN_NATIVE_TEST
Connection &ConnectionManager::getConnection(ConnectionClass findConnection)
{
    for (auto &conn : connections)
    {
        if (conn->getClass() == findConnection)
        {
            return *conn;
        }
    }
    // As a fallback, if there is at least one connection, return the first one.
    if (!connections.empty())
    {
        return *connections[0];
    }

    // Otherwise, create a static dummy (this should never happen in a properly configured system)
    static Cellular dummy;
    return dummy;
}
Cellular *ConnectionManager::cellular()
{
    for (auto &conn : connections)
    {
        if (conn->getClass() == ConnectionClass::CELLULAR)
        {
            return static_cast<Cellular *>(conn.get());
        }
    }
    return nullptr;
}
GPSData ConnectionManager::getLocation()
{
    Cellular *modem = cellular();
    return modem ? modem->getGPSData() : GPSData{};
}
bool ConnectionManager::stopLocation()
{
    Cellular *modem = cellular();
    return !modem || modem->stopGPS();
}
bool ConnectionManager::updateApn(const char *apn)
{
    Cellular *modem = cellular();
    return modem && modem->setApn(apn);
}
bool ConnectionManager::updateSimPin(const char *simPin)
{
    Cellular *modem = cellular();
    return modem && modem->setSimPin(simPin);
}
bool ConnectionManager::addWifiNetwork(const char *ssid, const char *password)
{
    WiFiConnection &cellConn = (WiFiConnection &)getConnection(ConnectionClass::WIFI);
    return cellConn.addNetwork(ssid, password);
}
#endif