// Where other copies of a program may be on the networks this device is on, for programs that play with each other over UDP (IPv4).
// Copyright (C) 2026 Geoff Woollams. GNU General Public License 3 or later.
//
// Every interface that is up counts: cards, bridges, tun, tap, WireGuard, Tailscale. Those that can broadcast are broadcast to.
// Through the others every address is greeted by itself: Tailscale's devices that are online (from the local API of the
// Tailscale on this device), the addresses of a subnet or route of at most 1024, and the far end of a point-to-point link.
// Addresses and names can be given too, for what can't be found.
//
// Lookups are made on a thread of their own, and nothing here waits for them. All functions but that thread are for one thread.
#ifndef PEERS_H
#define PEERS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct sockaddr_in;
// Called for each address. It mustn't wait (a socket that doesn't block) nor call anything else here.
typedef void PeersTo(void *user, const struct sockaddr_in *to);

typedef struct PeersSetup {
    const char *list;                // addresses or names, each with :PORT if it likes, separated by commas; may be NULL
    uint16_t port;                   // the program's first port
    unsigned ports;                  // how many copies on one device can have, from port on (at least 1)
    void (*log)(const char *line);   // told what was found, from peers_greet; may be NULL
} PeersSetup;

// Once the game uses the network. False if there is no memory or thread; the others then do nothing.
bool peers_start(const PeersSetup *setup);
// Doesn't wait for a lookup that is going on.
void peers_stop(void);

// The addresses due a greeting now. To be called often (ten times a second or more): they come a few at a time, so that a big
// subnet isn't flooded. found: someone to play with is known, so greetings can be seldom.
void peers_greet(bool found, PeersTo *to, void *user);
// Each network's broadcast address at the first port, for what the game broadcasts itself.
void peers_broadcast(PeersTo *to, void *user);
// The addresses of the list, for the same.
void peers_named(PeersTo *to, void *user);

// Whether an address (network byte order) is this device's own, loopback included.
bool peers_here(uint32_t ip);
// Whether peers_broadcast reaches it: what is broadcast then needn't be sent to it as well.
bool peers_in_broadcast(uint32_t ip);

#ifdef __cplusplus
}
#endif

#endif
