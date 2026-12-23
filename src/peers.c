// Where other copies of a program may be: see peers.h.
// Copyright (C) 2026 Geoff Woollams. GNU General Public License 3 or later.
//
// For tests, LAN_TEST_INTERFACES names the only interfaces used, separated by commas, and LAN_TEST_TAILSCALE another socket for
// Tailscale's local API.
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "peers.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

enum {
    CLOSE_RANGE = 16,         // a tunnel's far end, a small subnet: greeted as often as Tailscale's devices
    SWEEP_RANGE = 1024,       // the most addresses of a subnet greeted one by one
    SWEEP_ALL = 16384,        // and of all of them
    DEVICES = 4096,           // of Tailscale
    NAMES = 64,               // of the list
    STATUS_BYTES = 16 << 20,  // Tailscale's answer
    A_SECOND = 256,           // greetings sent one by one
    AT_ONCE = 64,
};

typedef struct Address { uint32_t ip; uint16_t port; } Address; // network byte order; port 0: the program's
typedef struct Addresses { Address *at; size_t count, room; } Addresses;
typedef struct Range { uint32_t first, mask; } Range; // host byte order
typedef struct Ranges { Range *at; size_t count, room; } Ranges;

// What was found, never changed once others can see it
typedef struct Found {
    Addresses broadcasts, named, devices, sweep, mine; // devices: Tailscale's and those of small ranges
    Ranges near; // the networks broadcast to
} Found;

enum Kind { BROADCASTS, NAMED, DEVICES_, SWEEP, KINDS };

typedef struct State {
    pthread_mutex_t mutex;
    pthread_cond_t wake;
    int users; // the program and the thread
    bool stop, found, changed;
    Found *now;
    char *list, *only, *tailscale;
    // the program's thread alone
    PeersSetup setup;
    size_t next[KINDS];
    bool going[KINDS];
    double due[KINDS], began, spent, room;
    unsigned rounds[KINDS];
} State;

static State *s_state;

static double Seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static void Add(Addresses *to, uint32_t ip, uint16_t port)
{
    if (to->count == to->room) {
        const size_t room = to->room ? to->room * 2 : 16;
        Address *at = realloc(to->at, room * sizeof(*at));
        if (!at) return;
        to->at = at, to->room = room;
    }
    memset(&to->at[to->count], 0, sizeof(Address));
    to->at[to->count].ip = ip;
    to->at[to->count++].port = port;
}

static void AddRange(Ranges *to, uint32_t first, uint32_t mask)
{
    if (to->count == to->room) {
        const size_t room = to->room ? to->room * 2 : 16;
        Range *at = realloc(to->at, room * sizeof(*at));
        if (!at) return;
        to->at = at, to->room = room;
    }
    to->at[to->count++] = (Range){first, mask};
}

static int Order(const void *a, const void *b)
{
    const Address *x = a, *y = b;
    const uint32_t p = ntohl(x->ip), q = ntohl(y->ip);
    return p != q ? (p < q ? -1 : 1) : (int)x->port - (int)y->port;
}

static void Tidy(Addresses *list) // in order, each once
{
    if (!list->count) return;
    qsort(list->at, list->count, sizeof(Address), Order);
    size_t kept = 1;
    for (size_t i = 1; i < list->count; i++)
        if (Order(&list->at[i], &list->at[kept - 1])) list->at[kept++] = list->at[i];
    list->count = kept;
}

static bool Has(const Addresses *list, uint32_t ip) // of a tidy list whose ports are 0
{
    const Address one = {ip, 0};
    return list->count && bsearch(&one, list->at, list->count, sizeof(Address), Order);
}

static bool Same(const Addresses *a, const Addresses *b)
{
    if (a->count != b->count) return false;
    for (size_t i = 0; i < a->count; i++)
        if (Order(&a->at[i], &b->at[i])) return false;
    return true;
}

static void Free(Found *found)
{
    if (!found) return;
    free(found->broadcasts.at), free(found->named.at), free(found->devices.at), free(found->sweep.at), free(found->mine.at);
    free(found->near.at);
    free(found);
}

// ---- interfaces

static bool Used(const State *state, const char *name) // eth0:1 is eth0's
{
    if (!state->only) return true;
    const size_t length = strcspn(name, ":");
    for (const char *at = state->only; *at;) {
        const size_t one = strcspn(at, ",");
        if (one == length && !strncmp(at, name, one)) return true;
        at += one + (at[one] == ',');
    }
    return false;
}

static void AddSweep(Found *found, uint32_t first, uint32_t mask)
{
    const uint32_t last = first | ~mask;
    if (!mask || last - first >= SWEEP_RANGE || first >> 24 == 127 || first >> 28 >= 14 || !(first >> 24)) return;
    const bool ends = last - first >= 3; // the first and last are no device's
    Addresses *to = last - first < CLOSE_RANGE ? &found->devices : &found->sweep;
    for (uint32_t ip = first + ends; ip <= last - ends && to->count < SWEEP_ALL; ip++) Add(to, htonl(ip), 0);
}

typedef struct Links { char (*names)[IFNAMSIZ]; size_t count; } Links;

static void ReadRoutes(Found *found, const Links *links) // what goes through interfaces that can't broadcast
{
    FILE *file = fopen("/proc/net/route", "re");
    if (!file) return;
    char line[512], name[IFNAMSIZ];
    unsigned to, gateway, flags, mask;
    while (fgets(line, sizeof line, file)) {
        if (sscanf(line, "%15s %x %x %x %*s %*s %*s %x", name, &to, &gateway, &flags, &mask) != 5 || !(flags & 1)) continue;
        for (size_t i = 0; i < links->count; i++)
            if (!strcmp(links->names[i], name)) {
                AddSweep(found, ntohl(to) & ntohl(mask), ntohl(mask));
                break;
            }
    }
    fclose(file);
}

static void ReadInterfaces(const State *state, Found *found)
{
    struct ifaddrs *list;
    if (getifaddrs(&list)) return;
    Links links = {0};
    for (const struct ifaddrs *i = list; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET) continue;
        const uint32_t mine = ((const struct sockaddr_in *)(const void *)i->ifa_addr)->sin_addr.s_addr, ip = ntohl(mine);
        Add(&found->mine, mine, 0);
        if (!i->ifa_netmask || !(i->ifa_flags & IFF_UP) || i->ifa_flags & IFF_LOOPBACK || ip >> 24 == 127 || !Used(state, i->ifa_name))
            continue;
        const uint32_t mask = ntohl(((const struct sockaddr_in *)(const void *)i->ifa_netmask)->sin_addr.s_addr);
        if (i->ifa_flags & IFF_BROADCAST && ~mask >= 3 && mask) {
            Add(&found->broadcasts, htonl(ip | ~mask), 0);
            AddRange(&found->near, ip & mask, mask);
            continue;
        }
        AddSweep(found, ip & mask, mask);
        if (i->ifa_flags & IFF_BROADCAST) continue;
        if (i->ifa_flags & IFF_POINTOPOINT && i->ifa_dstaddr && i->ifa_dstaddr->sa_family == AF_INET)
            AddSweep(found, ntohl(((const struct sockaddr_in *)(const void *)i->ifa_dstaddr)->sin_addr.s_addr), 0xffffffff);
        char(*names)[IFNAMSIZ] = realloc(links.names, (links.count + 1) * sizeof(*names));
        if (!names) continue;
        links.names = names;
        snprintf(links.names[links.count++], IFNAMSIZ, "%.*s", (int)strcspn(i->ifa_name, ":"), i->ifa_name);
    }
    freeifaddrs(list);
    ReadRoutes(found, &links);
    free(links.names);
    Tidy(&found->broadcasts), Tidy(&found->mine), Tidy(&found->sweep);
}

// ---- Tailscale's devices: JSON from its local API. Only what is asked for is read, the rest is passed over.

typedef struct Text { const char *at, *end; bool bad; } Text;

static char Look(Text *t)
{
    while (t->at < t->end && (*t->at == ' ' || *t->at == '\n' || *t->at == '\r' || *t->at == '\t')) t->at++;
    return t->at < t->end ? *t->at : 0;
}

static bool Take(Text *t, char c)
{
    if (Look(t) != c) return false;
    t->at++;
    return true;
}

static void String(Text *t, char *to, size_t size) // cut to size; escaped characters are left out
{
    size_t length = 0;
    if (!Take(t, '"')) t->bad = true;
    while (!t->bad) {
        if (t->at >= t->end) t->bad = true;
        else if (*t->at == '"') { t->at++; break; }
        else if (*t->at == '\\') t->at += t->end - t->at > 1 ? 2 : 1;
        else {
            if (length + 1 < size) to[length++] = *t->at;
            t->at++;
        }
    }
    if (size) to[length] = 0;
}

static void Skip(Text *t)
{
    int depth = 0;
    do {
        const char c = Look(t);
        if (c == '"') String(t, NULL, 0);
        else if (!c) t->bad = true;
        else {
            if (c == '{' || c == '[') depth++;
            else if (c == '}' || c == ']') depth--;
            t->at++;
            // a number or word, to its end
            if (!depth && !strchr("{}[]", c))
                while (t->at < t->end && !strchr(",}] \n\r\t", *t->at)) t->at++;
        }
    } while (depth > 0 && !t->bad);
}

static bool Next(Text *t, char *key, size_t size, bool *first) // the next member of an object that Take(t, '{') has begun
{
    if (t->bad || Take(t, '}')) return false;
    if (!*first && !Take(t, ',')) t->bad = true;
    *first = false;
    String(t, key, size);
    if (!Take(t, ':')) t->bad = true;
    return !t->bad;
}

static bool True(Text *t)
{
    const bool is = Look(t) == 't';
    Skip(t);
    return is;
}

static void ReadDevice(Text *t, Addresses *devices)
{
    char key[32], name[256] = "", text[64];
    uint32_t ips[4];
    size_t count = 0;
    bool first = true, online = false;
    if (Look(t) != '{') { Skip(t); return; }
    Take(t, '{');
    while (Next(t, key, sizeof key, &first)) {
        if (!strcmp(key, "Online")) online = True(t);
        else if (!strcmp(key, "DNSName") && Look(t) == '"') String(t, name, sizeof name);
        else if (!strcmp(key, "TailscaleIPs") && Take(t, '[')) {
            while (!t->bad && Look(t) == '"') {
                struct in_addr ip;
                String(t, text, sizeof text);
                if (count < 4 && inet_pton(AF_INET, text, &ip) == 1) ips[count++] = ip.s_addr;
                Take(t, ',');
            }
            if (!Take(t, ']')) t->bad = true;
        }
        else Skip(t);
    }
    if (t->bad || !online || strstr(name, ".mullvad.ts.net")) return; // (those are ways out to the internet, nobody's devices)
    for (size_t i = 0; i < count && devices->count < DEVICES; i++) Add(devices, ips[i], 0);
}

static void ReadStatus(const char *json, size_t length, Addresses *devices)
{
    Text t = {json, json + length, false};
    char key[32];
    bool first = true, tun = true;
    if (!Take(&t, '{')) return;
    while (Next(&t, key, sizeof key, &first)) {
        if (!strcmp(key, "TUN")) tun = True(&t);
        else if (!strcmp(key, "Peer") && Take(&t, '{')) {
            bool one = true;
            while (Next(&t, key, sizeof key, &one)) ReadDevice(&t, devices);
        }
        else Skip(&t);
    }
    if (!tun) devices->count = 0; // without an interface: only programs that go through its proxy reach them
}

static void ReadTailscale(const State *state, Addresses *devices)
{
    struct sockaddr_un at = {.sun_family = AF_UNIX};
    if (state->only && !state->tailscale && !strstr(state->only, "tailscale")) return;
    snprintf(at.sun_path, sizeof at.sun_path, "%s", state->tailscale ? state->tailscale : "/var/run/tailscale/tailscaled.sock");
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    const struct timeval limit = {.tv_sec = 2};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
    // (1.0, so that the answer comes in one piece)
    static const char ASK[] = "GET /localapi/v0/status HTTP/1.0\r\nHost: local-tailscaled.sock\r\n\r\n";
    char *text = NULL;
    size_t length = 0, room = 0;
    if (!connect(fd, (const struct sockaddr *)&at, sizeof at) && send(fd, ASK, sizeof ASK - 1, MSG_NOSIGNAL) == sizeof ASK - 1) {
        const double began = Seconds();
        while (length < STATUS_BYTES && Seconds() - began < 5) {
            if (room - length < 65536) {
                char *more = realloc(text, room += room + 131072);
                if (!more) break;
                text = more;
            }
            const ssize_t got = recv(fd, text + length, room - length - 1, 0);
            if (got <= 0) break;
            length += (size_t)got;
        }
    }
    close(fd);
    if (text) {
        text[length] = 0;
        const char *body = strstr(text, "\r\n\r\n");
        if (body && !strncmp(text, "HTTP/1.", 7) && !strncmp(text + 8, " 200", 4)) ReadStatus(body + 4, length - (size_t)(body + 4 - text), devices);
        free(text);
    }
    Tidy(devices);
}

// ---- the list

static bool ReadList(const char *list, Addresses *named) // false: a name couldn't be looked up
{
    int count = 0;
    bool all = true;
    for (const char *at = list; at && *at && count < NAMES; count++) {
        const size_t length = strcspn(at, ",");
        char name[256];
        snprintf(name, sizeof name, "%.*s", (int)(length < sizeof name ? length : 0), at);
        at += length + (at[length] == ',');
        char *from = name + strspn(name, " \t"), *colon = strrchr(from, ':');
        long port = 0;
        from[strcspn(from, " \t")] = 0;
        if (colon && (colon < from + strlen(from))) {
            char *end;
            port = strtol(colon + 1, &end, 10);
            if (*end || end == colon + 1 || port < 1 || port > 65535) continue;
            *colon = 0;
        }
        if (!*from) continue;
        const struct addrinfo want = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM};
        struct addrinfo *found;
        if (getaddrinfo(from, NULL, &want, &found)) {
            all = false;
            continue;
        }
        for (const struct addrinfo *i = found; i; i = i->ai_next)
            Add(named, ((const struct sockaddr_in *)(const void *)i->ai_addr)->sin_addr.s_addr, htons((uint16_t)port));
        freeaddrinfo(found);
    }
    Tidy(named);
    return all;
}

// ---- the thread

static void Leave(State *state) // with the mutex held
{
    const bool last = !--state->users;
    pthread_mutex_unlock(&state->mutex);
    if (!last) return;
    Free(state->now);
    free(state->list), free(state->only), free(state->tailscale);
    pthread_cond_destroy(&state->wake);
    pthread_mutex_destroy(&state->mutex);
    free(state);
}

static void Copy(Addresses *to, const Addresses *from)
{
    for (size_t i = 0; i < from->count; i++) Add(to, from->at[i].ip, from->at[i].port);
}

static void Show(State *state, const Addresses *devices, const Addresses *named)
{
    Found *found = calloc(1, sizeof *found);
    if (!found) return;
    ReadInterfaces(state, found);
    Copy(&found->devices, devices);
    Tidy(&found->devices);
    Copy(&found->named, named);
    pthread_mutex_lock(&state->mutex);
    Found *old = state->now;
    if (old && Same(&old->broadcasts, &found->broadcasts) && Same(&old->named, &found->named) && Same(&old->mine, &found->mine) &&
        Same(&old->devices, &found->devices) && Same(&old->sweep, &found->sweep) &&
        old->near.count == found->near.count &&
        (!old->near.count || !memcmp(old->near.at, found->near.at, old->near.count * sizeof(Range)))) old = found;
    else state->now = found, state->changed = true;
    pthread_mutex_unlock(&state->mutex);
    Free(old);
}

static void *Run(void *user)
{
    State *state = user;
    Addresses devices = {0}, named = {0};
    double ask = 0, resolve = 0;
    pthread_mutex_lock(&state->mutex);
    while (!state->stop) {
        const bool seldom = state->found;
        pthread_mutex_unlock(&state->mutex);
        Show(state, &devices, &named); // first, as the rest can take long
        if (Seconds() >= ask) {
            devices.count = 0;
            ReadTailscale(state, &devices);
            ask = Seconds() + (seldom ? 60 : 10);
            Show(state, &devices, &named);
        }
        if (state->list && Seconds() >= resolve) {
            Addresses now = {0};
            const bool all = ReadList(state->list, &now);
            if (!all) Copy(&now, &named), Tidy(&now); // (a name that can't be looked up just now keeps what it was)
            free(named.at);
            named = now;
            Show(state, &devices, &named);
            resolve = Seconds() + (all ? 60 : 10);
        }
        struct timespec until;
        clock_gettime(CLOCK_MONOTONIC, &until);
        until.tv_sec += 2;
        pthread_mutex_lock(&state->mutex);
        if (!state->stop) pthread_cond_timedwait(&state->wake, &state->mutex, &until);
    }
    free(devices.at), free(named.at);
    Leave(state);
    return NULL;
}

static char *Environment(const char *name)
{
    const char *value = getenv(name);
    return value && *value ? strdup(value) : NULL;
}

bool peers_start(const PeersSetup *setup)
{
    peers_stop();
    State *state = calloc(1, sizeof *state);
    if (!state) return false;
    state->setup = *setup;
    if (!state->setup.ports) state->setup.ports = 1;
    state->list = setup->list && *setup->list ? strdup(setup->list) : NULL;
    state->setup.list = NULL;
    state->only = Environment("LAN_TEST_INTERFACES");
    state->tailscale = Environment("LAN_TEST_TAILSCALE");
    state->users = 2;
    state->began = state->spent = Seconds();
    state->room = AT_ONCE;
    pthread_mutex_init(&state->mutex, NULL);
    pthread_condattr_t clock;
    pthread_condattr_init(&clock);
    pthread_condattr_setclock(&clock, CLOCK_MONOTONIC);
    pthread_cond_init(&state->wake, &clock);
    pthread_condattr_destroy(&clock);
    pthread_attr_t detached;
    pthread_attr_init(&detached);
    pthread_attr_setdetachstate(&detached, PTHREAD_CREATE_DETACHED);
    pthread_t thread;
    const bool running = !pthread_create(&thread, &detached, Run, state);
    pthread_attr_destroy(&detached);
    if (!running) {
        state->users = 1;
        pthread_mutex_lock(&state->mutex);
        Leave(state);
        return false;
    }
    s_state = state;
    return true;
}

void peers_stop(void)
{
    State *state = s_state;
    if (!state) return;
    s_state = NULL;
    pthread_mutex_lock(&state->mutex);
    state->stop = true;
    pthread_cond_signal(&state->wake);
    Leave(state);
}

// ---- for the program's thread

static void To(const Address *address, uint16_t port, PeersTo *to, void *user)
{
    struct sockaddr_in at;
    memset(&at, 0, sizeof at);
    at.sin_family = AF_INET;
    at.sin_addr.s_addr = address->ip;
    at.sin_port = address->port ? address->port : htons(port);
    to(user, &at);
}

static void Tell(State *state)
{
    if (!state->setup.log) return;
    const Found *now = state->now;
    char line[1024];
    size_t length = (size_t)snprintf(line, sizeof line, "broadcasts to");
    for (size_t i = 0; i < now->broadcasts.count; i++) {
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &now->broadcasts.at[i].ip, ip, sizeof ip);
        if (length + sizeof ip + 120 > sizeof line) {
            length += (size_t)snprintf(line + length, sizeof line - length, " and %zu more", now->broadcasts.count - i);
            break;
        }
        length += (size_t)snprintf(line + length, sizeof line - length, "%s %s", i ? "," : "", ip);
    }
    snprintf(line + length, sizeof line - length, "%s; one by one to %zu devices, %zu addresses of tunnels, %zu named",
             now->broadcasts.count ? "" : " no network", now->devices.count, now->sweep.count, now->named.count);
    state->setup.log(line);
}

void peers_greet(bool found, PeersTo *to, void *user)
{
    State *state = s_state;
    if (!state) return;
    const double now = Seconds();
    pthread_mutex_lock(&state->mutex);
    state->found = found;
    if (!state->now) {
        pthread_mutex_unlock(&state->mutex);
        return;
    }
    if (state->changed) { // someone may be on what is new
        state->changed = false;
        for (int i = 0; i < KINDS; i++) state->next[i] = 0, state->going[i] = false, state->due[i] = 0, state->rounds[i] = 0;
        Tell(state);
    }
    state->room += (now - state->spent) * A_SECOND;
    if (state->room > AT_ONCE) state->room = AT_ONCE;
    state->spent = now;
    const double alone = now - state->began;
    const double every[KINDS] = {found ? 10 : 3, found ? 10 : 3, found ? 30 : 3, found ? 60 : alone < 60 ? 5 : 20};
    const Addresses *lists[KINDS] = {&state->now->broadcasts, &state->now->named, &state->now->devices, &state->now->sweep};
    for (int kind = 0; kind < KINDS; kind++) {
        const Addresses *list = lists[kind];
        if (!state->going[kind] && now >= state->due[kind] && list->count) {
            state->going[kind] = true, state->next[kind] = 0;
            state->rounds[kind]++;
        }
        while (state->going[kind]) {
            if (state->next[kind] >= list->count) {
                state->going[kind] = false;
                state->due[kind] = now + every[kind]; // (from its end, so that a long one leaves room for the next kind)
                break;
            }
            // Few addresses: every port. Many: the first, and from the second time round another with it
            const bool many = kind >= DEVICES_ && list->count > AT_ONCE;
            const Address *address = &list->at[state->next[kind]];
            const unsigned ports = address->port || (many && (state->rounds[kind] < 2 || state->setup.ports < 2)) ? 1 : many ? 2 : state->setup.ports;
            if (kind >= DEVICES_) {
                if (state->room < ports) break;
                state->room -= ports;
            }
            state->next[kind]++;
            if (kind >= DEVICES_ && Has(&state->now->mine, address->ip)) continue;
            for (unsigned i = 0; i < ports; i++)
                To(address, (uint16_t)(state->setup.port + (many && i ? 1 + state->rounds[kind] % (state->setup.ports - 1) : i)), to, user);
        }
    }
    pthread_mutex_unlock(&state->mutex);
}

static void Each(const Addresses *list, PeersTo *to, void *user)
{
    for (size_t i = 0; i < list->count; i++) To(&list->at[i], s_state->setup.port, to, user);
}

void peers_broadcast(PeersTo *to, void *user)
{
    if (!s_state) return;
    pthread_mutex_lock(&s_state->mutex);
    if (s_state->now) Each(&s_state->now->broadcasts, to, user);
    pthread_mutex_unlock(&s_state->mutex);
}

void peers_named(PeersTo *to, void *user)
{
    if (!s_state) return;
    pthread_mutex_lock(&s_state->mutex);
    if (s_state->now) Each(&s_state->now->named, to, user);
    pthread_mutex_unlock(&s_state->mutex);
}

bool peers_here(uint32_t ip)
{
    if (ntohl(ip) >> 24 == 127) return true;
    if (!s_state) return false;
    pthread_mutex_lock(&s_state->mutex);
    const bool here = s_state->now && Has(&s_state->now->mine, ip);
    pthread_mutex_unlock(&s_state->mutex);
    return here;
}

bool peers_in_broadcast(uint32_t ip)
{
    bool in = false;
    if (!s_state) return false;
    pthread_mutex_lock(&s_state->mutex);
    for (size_t i = 0; s_state->now && !in && i < s_state->now->near.count; i++)
        in = (ntohl(ip) & s_state->now->near.at[i].mask) == s_state->now->near.at[i].first;
    pthread_mutex_unlock(&s_state->mutex);
    return in;
}
