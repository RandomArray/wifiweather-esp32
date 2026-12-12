#pragma once

#include <cstddef>
#include <cstdint>

constexpr unsigned KnownNetworkLimit = 8;
constexpr uint8_t KnownNetworksVersion = 1;
constexpr uint32_t JoinTimeoutMs = 15000;
constexpr uint32_t JoinFailureGraceMs = 3000;
constexpr uint32_t LinkRetryMs = 30000;

struct Credentials {
    char ssid[33];
    char password[65];
};

struct WifiChoice {
    char ssid[33];
    int strength;
    bool secured;
};

// Saved networks, most recently connected first. Stored as one NVS blob.
struct KnownNetworks {
    uint8_t version = KnownNetworksVersion;
    uint8_t count = 0;
    Credentials list[KnownNetworkLimit]{};

    int find(const char *ssid) const;
    // Moves the network to the front, updating its password; drops the oldest when full.
    bool remember(const Credentials &network);
    bool forget(const char *ssid);
    // Repairs a blob read from flash; returns false if it is not a usable list.
    bool sanitize();
};

enum class LinkCommand : uint8_t { None, Join, Scan, Stop };

// Non-blocking reconnect policy. The caller owns the radio and performs each command:
// try the last network directly (finds hidden SSIDs), then scan and try the strongest
// saved networks in range, then rest the radio so manual scans work, and repeat.
struct WifiLink {
    enum class State : uint8_t { Off, Joining, Scanning, Waiting, Online };
    State state = State::Off;
    int target = -1;
    uint32_t started = 0;
    uint32_t deadline = 0;
    uint32_t tried = 0;

    void reset() { state = State::Off; target = -1; tried = 0; }
    // A manual scan stopped any join in progress; choose from its results when it ends.
    void scanStarted();
    LinkCommand update(uint32_t now, bool connected, bool failed, bool scanning, const KnownNetworks &known,
                       const WifiChoice *visible, unsigned visibleCount);

private:
    LinkCommand join(uint32_t now, int index);
};

int strongestKnown(const KnownNetworks &known, const WifiChoice *visible, unsigned visibleCount, uint32_t skip);
