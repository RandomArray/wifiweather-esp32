#include "wifi_networks.h"

#include <climits>
#include <cstring>

int KnownNetworks::find(const char *ssid) const {
    for (unsigned i = 0; i < count; ++i) {
        if (strcmp(list[i].ssid, ssid) == 0) return int(i);
    }
    return -1;
}

bool KnownNetworks::remember(const Credentials &network) {
    if (!network.ssid[0]) return false;
    int index = find(network.ssid);
    if (index == 0 && strcmp(list[0].password, network.password) == 0) return false;
    unsigned shift = index >= 0 ? unsigned(index) : (count < KnownNetworkLimit ? count++ : count - 1);
    memmove(&list[1], &list[0], shift * sizeof(Credentials));
    list[0] = network;
    return true;
}

bool KnownNetworks::forget(const char *ssid) {
    int index = find(ssid);
    if (index < 0) return false;
    memmove(&list[index], &list[index + 1], (count - index - 1) * sizeof(Credentials));
    list[--count] = {};
    return true;
}

bool KnownNetworks::sanitize() {
    if (version != KnownNetworksVersion || count > KnownNetworkLimit) return false;
    unsigned kept = 0;
    for (unsigned i = 0; i < count; ++i) {
        Credentials entry = list[i];
        entry.ssid[sizeof(entry.ssid) - 1] = '\0';
        entry.password[sizeof(entry.password) - 1] = '\0';
        list[i] = {};
        if (!entry.ssid[0] || find(entry.ssid) >= 0) continue;
        list[kept++] = entry;
    }
    for (unsigned i = kept; i < KnownNetworkLimit; ++i) list[i] = {};
    count = kept;
    return true;
}

int strongestKnown(const KnownNetworks &known, const WifiChoice *visible, unsigned visibleCount, uint32_t skip) {
    int best = -1;
    int strength = INT_MIN;
    for (unsigned i = 0; i < visibleCount; ++i) {
        int index = known.find(visible[i].ssid);
        if (index >= 0 && !(skip & (1U << index)) && visible[i].strength > strength) {
            best = index;
            strength = visible[i].strength;
        }
    }
    return best;
}

LinkCommand WifiLink::join(uint32_t now, int index) {
    state = State::Joining;
    target = index;
    tried |= 1U << index;
    started = now;
    deadline = now + JoinTimeoutMs;
    return LinkCommand::Join;
}

void WifiLink::scanStarted() {
    if (state == State::Joining || state == State::Waiting) state = State::Scanning;
}

LinkCommand WifiLink::update(uint32_t now, bool connected, bool failed, bool scanning, const KnownNetworks &known,
                             const WifiChoice *visible, unsigned visibleCount) {
    if (!known.count) {
        bool active = state == State::Joining || state == State::Online;
        reset();
        return active ? LinkCommand::Stop : LinkCommand::None;
    }
    if (target >= int(known.count)) target = -1;
    switch (state) {
        case State::Off:
            tried = 0;
            return join(now, 0);
        case State::Online:
            if (connected) return LinkCommand::None;
            tried = 0;
            return join(now, target >= 0 ? target : 0);
        case State::Joining:
            if (connected) {
                state = State::Online;
                tried = 0;
                return LinkCommand::None;
            }
            if (int32_t(now - deadline) < 0 && !(failed && now - started >= JoinFailureGraceMs)) {
                return LinkCommand::None;
            }
            // A failed direct join scans for alternatives; a failed scan pick tries the next one.
            if (tried == (1U << target) && !scanning) {
                state = State::Scanning;
                return LinkCommand::Scan;
            }
            break;
        case State::Scanning:
            if (scanning) return LinkCommand::None;
            break;
        case State::Waiting:
            if (int32_t(now - deadline) < 0) return LinkCommand::None;
            tried = 0;
            return join(now, 0);
    }
    int next = strongestKnown(known, visible, visibleCount, tried);
    if (next >= 0) return join(now, next);
    state = State::Waiting;
    target = -1;
    deadline = now + LinkRetryMs;
    return LinkCommand::Stop;
}
