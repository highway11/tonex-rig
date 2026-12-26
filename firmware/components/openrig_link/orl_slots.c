#include "orl_slots.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orl_session.h"

static const char *TAG = "slots";

#define COMMIT_PAUSE_MS 10       // measured: a commit straight after the chunks can cost some audio

static uint8_t s_reply[ORL_MAX_FROM_PEDAL];

esp_err_t orl_slot_assets(uint8_t slot, orl_asset_t out[ORL_KINDS])
{
    size_t len;
    ESP_RETURN_ON_ERROR(orl_request(ORL_READ, 0x55, &slot, 1, 0x1E, 5, slot, s_reply, &len), TAG, "asset list");
    return orl_parse_assets(s_reply, len, out) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t orl_slot_state(uint8_t slot, orl_slot_kind_t *kind, orl_state_t *out, unsigned *extras)
{
    size_t len;
    ESP_RETURN_ON_ERROR(orl_request(ORL_READ, 0x25, &slot, 1, 0x63, 5, slot, s_reply, &len), TAG, "preset");
    *kind = orl_parse_state(s_reply, len, out, extras);
    return ESP_OK;
}

esp_err_t orl_slot_fxx(uint8_t slot, orl_state_t *io, bool *trigger)
{
    size_t len;
    ESP_RETURN_ON_ERROR(orl_request(ORL_READ, 0x6B, (const uint8_t[]){ 7, slot }, 2, ORL_RX_FXX, 6, slot, s_reply, &len), TAG, "1.4 settings");
    return orl_parse_fxx(s_reply, len, slot, io, trigger) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static esp_err_t mode(orl_level_t level, const uint8_t *p, size_t n, orl_mode_t *out)
{
    size_t len;
    esp_err_t err = orl_request(level, 0x6B, p, n, ORL_RX_MODE, 5, 10, s_reply, &len);
    return err != ESP_OK ? err : orl_parse_mode(s_reply, len, out) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t orl_mode_get(orl_mode_t *out) { return mode(ORL_READ, (const uint8_t[]){ 10, 0 }, 2, out); }
esp_err_t orl_mode_set(bool high, orl_mode_t *out) { return mode(ORL_LIVE, (const uint8_t[]){ 10, 1, high, 0 }, 4, out); }   // 0: not to flash

esp_err_t orl_slot_data(uint8_t slot, int kind, size_t total, uint8_t *out)
{
    for (size_t off = 0; off < total;) {
        uint8_t p[8];
        size_t n = total - off < ORL_READ_CHUNK ? total - off : ORL_READ_CHUNK, len;
        size_t k = orl_asset_read_payload(slot, kind, off, n, p);
        ESP_RETURN_ON_ERROR(orl_request(ORL_READ, 0x56, p, k, 0x1F, -1, 0, s_reply, &len), TAG, "capture");
        ESP_RETURN_ON_FALSE(orl_parse_asset_read(s_reply, len, slot, kind, off, n, out + off),
                            ESP_ERR_INVALID_CRC, TAG, "bad data from slot %d", slot + 1);
        off += n;
    }
    return ESP_OK;
}

static esp_err_t upload(const orl_upload_t *u, const orl_slot_write_t *w)
{
    uint8_t cmd, ack, at, p[ORL_MAX_TO_PEDAL];
    size_t n = orl_upload_begin(u, &cmd, p, &ack);
    ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ack, 5, u->slot, s_reply, NULL), TAG, "begin");
    const int chunks = orl_upload_chunks(u);
    for (int i = 0; i < chunks; i++) {
        n = orl_upload_chunk(u, i, p);
        ESP_RETURN_ON_ERROR(orl_post(ORL_SLOT, 0x11, p, n), TAG, "chunk");
        vTaskDelay(1);
        if (i % 8 == 7) {
            ESP_RETURN_ON_ERROR(orl_barrier(), TAG, "barrier");
            if (w->stop(w->arg)) return ESP_ERR_NOT_FINISHED;
        }
    }
    ESP_RETURN_ON_ERROR(orl_barrier(), TAG, "barrier");
    vTaskDelay(pdMS_TO_TICKS(COMMIT_PAUSE_MS));
    n = orl_upload_commit(u, &cmd, p, &ack, &at);
    size_t len;
    ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ack, 5, u->slot, s_reply, &len), TAG, "commit");
    ESP_RETURN_ON_FALSE(at < len - 1 && s_reply[at] == 0, ESP_ERR_INVALID_RESPONSE, TAG,
                        "pedal rejected capture %d for slot %d", u->kind, u->slot + 1);
    return ESP_OK;
}

// Firmware 1.3.68 and later keep settings per slot that the library doesn't carry. Whatever the slot
// held before would stay, so they go back to what an empty slot has. (Bands sent without a block are every
// block's, and each block's own are dropped: the Dynamic EQs' here on 1.3.73 and later, dqs_slot_set_all;
// the band EQs' with the settings' 0x3B on 1.3.77 and later, eqs_slot_set_all.)
static esp_err_t reset_extras(uint8_t slot)
{
    uint8_t cmd, ack, p[ORL_MAX_TO_PEDAL], blocks[3];
    size_t n, len;
    for (int i = 0; i < ORL_RESET_MSGS; i++) {
        n = orl_reset_msg(slot, i, &cmd, p, &ack);
        ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ack, 5, slot, s_reply, NULL), TAG, "reset %02x", cmd);
    }
    ESP_RETURN_ON_ERROR(orl_request(ORL_READ, 0x5C, &slot, 1, 0x4E, 5, slot, s_reply, &len), TAG, "EQ cuts");
    int found = orl_parse_eq_cuts(s_reply, len, slot, blocks);
    ESP_RETURN_ON_FALSE(found >= 0, ESP_ERR_INVALID_RESPONSE, TAG, "EQ cuts reply");
    for (int i = 0; i < found; i++) {
        n = orl_clear_eq_cut(slot, blocks[i], &cmd, p, &ack);
        ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ack, 5, slot, s_reply, NULL), TAG, "EQ cut");
    }
    return ESP_OK;
}

esp_err_t orl_slot_write(uint8_t slot, const orl_slot_write_t *w)
{
    uint8_t cmd, ack, p[ORL_MAX_TO_PEDAL];
    size_t n, len;
    orl_asset_t have[ORL_KINDS];
    ESP_RETURN_ON_ERROR(orl_slot_assets(slot, have), TAG, "slot %d", slot + 1);
    for (int k = 1; k < ORL_KINDS; k++) {
        if (!have[k].present || w->asset[k]) continue;
        n = orl_clear_asset(slot, k, &cmd, p, &ack);
        ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ack, 5, slot, s_reply, NULL), TAG, "clear");
    }
    // A long IR uses the slot's Cab 2 space, so Cab 1 goes before Cab 2.
    for (int k = 0; k < ORL_KINDS; k++) {
        if (!w->asset[k]) continue;
        const uint8_t *data = w->data(k, w->arg);
        ESP_RETURN_ON_FALSE(data && orl_asset_ok(k, w->asset[k]), ESP_ERR_NOT_FOUND, TAG, "no data for capture %d", k);
        const orl_upload_t u = { .slot = slot, .kind = k, .a = w->asset[k], .data = data };
        esp_err_t err = upload(&u, w);
        if (err != ESP_OK) return err;
    }
    for (int i = 0; i < ORL_STATE_MSGS; i++) {
        n = orl_state_msg(w->state, slot, i, &cmd, p, &ack);
        ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ack, -1, 0, s_reply, &len), TAG, "settings");
        ESP_RETURN_ON_FALSE(cmd != 0x35 || s_reply[6] == 0, ESP_ERR_INVALID_RESPONSE, TAG,
                            "pedal rejected the settings for slot %d", slot + 1);
    }
    orl_status_t st;
    orl_get_status(&st);
    const orl_fw_t fw = orl_fw(st.ping.fw);
    if (fw >= ORL_FW_68) {
        ESP_RETURN_ON_ERROR(reset_extras(slot), TAG, "slot %d", slot + 1);
        for (uint8_t b = 0; b < ORL_EQ_BLOCKS; b++) {              // what each EQ has of its own
            n = orl_eq_cut_msg(w->state, slot, b, &cmd, p, &ack);
            if (n) ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ack, 5, slot, s_reply, NULL), TAG, "EQ cut");
            if (fw < ORL_FW_81 || orl_eq_bands(w->state, b) == w->state->b + ORL_ST_EQ_EXT) continue;
            n = orl_eq_bands_msg(w->state, slot, b, &cmd, p, &ack);
            ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ack, 5, slot, s_reply, NULL), TAG, "EQ bands");
        }
    }
    for (uint8_t b = 0; b < ORL_EQ_BLOCKS && fw >= ORL_FW_68; b++) {       // reset_extras gave them all the usual bands
        if (!orl_is_dyneq(w->state, b)) continue;
        n = orl_dyneq_msg(w->state, slot, b, fw >= ORL_FW_73, &cmd, p, &ack);
        ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ack, 5, slot, s_reply, NULL), TAG, "Dynamic EQ");
        if (fw < ORL_FW_73) break;                       // every block's: tone_dyneq_fit made them the same
    }
    if (fw >= ORL_FW_141) {                              // these stay from what the slot held before, so always look
        static EXT_RAM_BSS_ATTR orl_state_t there;
        bool trigger;
        ESP_RETURN_ON_ERROR(orl_slot_fxx(slot, &there, &trigger), TAG, "slot %d", slot + 1);
        if (trigger) {
            static const uint8_t NONE[ORL_TRIGGER];
            p[0] = 8, p[1] = 1, p[2] = slot;
            memcpy(p + 3, NONE, sizeof(NONE));
            ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, 0x6B, p, 3 + sizeof(NONE), ORL_RX_FXX, 6, slot, s_reply, NULL), TAG, "Level Trigger");
        }
        for (int i = 0; i < ORL_FXX_MSGS; i++) {
            n = orl_fxx_msg(w->state, &there, slot, i, &cmd, p);
            if (n) ESP_RETURN_ON_ERROR(orl_request(ORL_SLOT, cmd, p, n, ORL_RX_FXX, 6, slot, s_reply, NULL), TAG, "1.4 settings");
        }
    }
    // So the session knows at once that this slot can be selected.
    return orl_request(ORL_READ, 0x01, NULL, 0, ORL_RX_PING, -1, 0, s_reply, NULL);
}

esp_err_t orl_autosave_on(bool *on)
{
    size_t len;
    ESP_RETURN_ON_ERROR(orl_request(ORL_READ, 0x22, NULL, 0, 0x62, -1, 0, s_reply, &len), TAG, "auto-save");
    ESP_RETURN_ON_FALSE(len > 6, ESP_ERR_INVALID_RESPONSE, TAG, "auto-save reply");
    *on = s_reply[5] != 0;
    return ESP_OK;
}
