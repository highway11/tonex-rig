// WiFi: the home network if one is saved and in reach, else a hotspot of our own. Off until switched
// on from the touchscreen; remembers that over a restart. Thread safe, returns at once.
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum { NET_OFF, NET_STARTING, NET_HOME, NET_HOTSPOT } net_state_t;

typedef struct {
    net_state_t state;
    char        name[33];        // the network we are on or make
    char        pass[17];        // of the hotspot
    char        ip[16];
    char        home[33];        // the saved home network, "" = none
    bool        home_failed;     // it was tried and could not be joined
    char        code[7];         // a browser has to show this once
} net_info_t;

void net_start(void);
void net_get(net_info_t *out);
void net_on(bool on);
bool net_wanted(void);
void net_use_hotspot(bool hotspot);                      // false = try home again
void net_set_home(const char *name, const char *pass);   // name "" = forget. Switches over a moment later.
char *net_scan(void);                                    // ["name",...]; takes a few seconds; free() it

// Browsers: a code from the screen buys a key that stays valid.
bool net_pair(const char *code, char key[33]);           // false = wrong; five wrong ones change the code
bool net_key_ok(const char *key);
void net_forget_browsers(void);
