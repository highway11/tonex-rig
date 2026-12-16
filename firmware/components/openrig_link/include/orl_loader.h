// The pedal's boot ROM loader (SDP, USB 1FC9:0135): writes RAM only, then starts what it wrote.
// Use with orl_restart(true) (orl_session.h).
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "orl_bundle.h"

typedef struct {
    const orl_bundle_t *b;                          // stays valid until done() is called
    void (*progress)(uint32_t sent, uint32_t total);    // from the USB task
    void (*done)(esp_err_t err, const char *why);       // from the USB task; why = NULL when it started
} orl_loader_job_t;

// The job runs as soon as the loader is plugged in (at once if it already is). Only one at a time.
// orl_usb_loader_cancel takes back a job that hasn't started: true if there was one (then done() never comes).
void orl_usb_loader_run(const orl_loader_job_t *job);
bool orl_usb_loader_cancel(void);
bool orl_usb_loader_present(void);                  // the pedal sits in its loader (blue light)
