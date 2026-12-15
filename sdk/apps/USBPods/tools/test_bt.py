"""Run the actual Bluetooth application state machine with native SDK stubs."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

app = Path(__file__).resolve().parents[1]
compiler = next((shutil.which(name) for name in ("gcc", "clang", "cc") if shutil.which(name)), None)
if not compiler:
    raise SystemExit("A host C compiler is required")
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--ldac", action="store_true", help="also verify LDAC-only and LDAC+LHDC builds")
args = parser.parse_args()

source = (app / "bt.c").read_text()
header = (app / "include/usbpods.h").read_text()
source = re.sub(r'^#include.*$', '', source, flags=re.M)
header = re.sub(r'^#include.*$', '', header, flags=re.M)

preamble = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int spinlock_t;
#define spin_lock(x) ((void)(x))
#define spin_unlock(x) ((void)(x))
struct sys_event { u16 type; u8 from, len; u8 payload[]; };
struct bt_event { u8 event, args[7]; u32 value; };
#define BIT(n) (1u << (n))
#define MIN(a,b) ((a) < (b) ? (a) : (b))
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define A2DP_SRC_CH 0x2000
#define HFP_AG_CH 0x80
#define A2DP_CH 0x04
#define Q_CALLBACK 1
#define BT_EVENT_FROM_HCI 2
#define BT_EVENT_FROM_CON 3
#define TCFG_STATUS_LED_IO 14
#define TCFG_RF_SWITCH_IO 1
#define TCFG_RF_SWITCH_EXTERNAL 0
#define TCFG_RF_SWITCH_INTERNAL 1
#define IO_GROUP_NUM 16
static struct { u32 IN, OUT, DIR; } port_a;
#define JL_PORTA (&port_a)
/* Native interfaces are stubbed; tests exercise application transitions. */
enum {
    USER_CTRL_INQUIRY_CANCEL = 100,
    USER_CTRL_CONNECTION_CANCEL, USER_CTRL_DISCONNECTION_HCI,
    USER_CTRL_WRITE_SCAN_DISABLE, USER_CTRL_WRITE_CONN_DISABLE,
    USER_CTRL_SEARCH_DEVICE, USER_CTRL_START_CONNEC_VIA_ADDR,
    USER_CTRL_PAIR,
    USER_CTRL_READ_REMOTE_NAME,
    BT_STATUS_INIT_OK, BT_STATUS_FIRST_CONNECTED, BT_STATUS_ENCRY_COMPLETE,
    BT_STATUS_CONN_A2DP_CH, BT_STATUS_DISCON_A2DP_CH, BT_STATUS_FIRST_DISCONNECT,
    HCI_EVENT_USER_CONFIRMATION_REQUEST, HCI_EVENT_INQUIRY_COMPLETE,
    HCI_EVENT_CONNECTION_COMPLETE, HCI_EVENT_DISCONNECTION_COMPLETE
};
static int os_taskq_post_type(const char *, int, int, int *);
static void lmp_set_sniff_establish_by_remote(u8);
static void bt_emitter_set_enable_flag(u8);
static u32 bt_emitter_cmd_prepare(int, u16, u8 *);
static u32 bt_cmd_prepare_for_addr(u8 *, int, u16, u8 *);
static u32 bt_cmd_prepare(int, u16, u8 *);
static void *btstack_get_conn_device(u8 *);
static u16 bt_get_curr_channel_state_for_addr(u8 *);
static void bt_emitter_send_media_toggle(u8 *, u8);
static void delete_link_key(u8 *, u8);
static int bt_a2dp_source_init(void *, u16, int);
static int bt_hfp_ag_buf_init(void *, int, int);
static void bt_set_disable_hfp_ag_flag(u8);
static void bt_set_emitter_pin_code_flag(u8);
static void bt_inquiry_result_handle_register(u8 (*)(char *, u8, u8 *, u32, char));
static void bt_read_remote_name_handle_register(void (*)(u8, u8 *, u8 *));
static int gpio_set_pull_up(int, int);
static int gpio_set_pull_down(int, int);
static int gpio_set_die(int, int);
static int gpio_direction_output(int, int);
static void bt_max_pwr_set(int, int, int, int);
static void bredr_set_fix_pwr(u8);
static void bt_set_user_ctrl_conn_num(u8);
static void set_bt_data_rate_acl_3mbs_mode(u8);
static void bt_set_page_timeout_value(u16);
static void bt_set_super_timeout_value(u16);
static void bt_set_simple_pair_param(u8, u8, u8);
static void lmp_set_sniff_disable(void);
static void bt_change_hci_class_type(u32);
static int btstack_init(void);
static u16 sys_timer_add(void *, void (*)(void *), u32);
"""

tests = r"""
static struct usbpods_settings cfg;
static u8 native_emitter;
static u8 native_acl, native_avdtp;
static u16 native_channels;
static u8 battery_level = 0xff, ag_initialized, calls_disabled;
/* Prefix of the SDK configuration read by the native A2DP implementation. */
struct _stack_config {
    u32 device_class;
    u16 page_timeout, supervision_timeout, pending_sdp;
    u16 support_profile;
};
static struct _stack_config native_config;
struct _stack_config *user_stack_configs = &native_config;
static int source_requests, dial_requests, remembered, media_starts, stops;
static int native_a2dp_result;
static int addressed_disconnects;
static u8 (*inquiry_cb)(char *, u8, u8 *, u32, char);
static void (*name_cb)(u8, u8 *, u8 *);
static int name_requests;
static int pump_posts, fail_pump_post;
static int disconnect_posts, defer_disconnect, in_disconnect_worker, fail_disconnect_post;
static int native_disconnect_result;
static const u8 test_addr[6] = {1, 2, 3, 4, 5, 6};
static int os_taskq_post_type(const char *task, int type, int argc, int *argv) {
    assert(type == Q_CALLBACK && argc == 3);
    if (!strcmp(task, "app_core")) {
        assert(argv[0] == (int)(uintptr_t)disconnect_worker && argv[1] == 1 && !argv[2]);
        disconnect_posts++;
        if (fail_disconnect_post) return -1;
        if (!defer_disconnect) {
            in_disconnect_worker = 1;
            disconnect_worker(NULL);
            in_disconnect_worker = 0;
        }
        return 0;
    }
    assert(!strcmp(task, "btstack"));
    if (argv[0] == (int)(uintptr_t)pump_dispatch) {
        pump_posts++;
        if (fail_pump_post) return -1;
    }
    return 0;
}
static void lmp_set_sniff_establish_by_remote(u8 en) { assert(en == 1); }
static void bt_emitter_set_enable_flag(u8 en) { native_emitter = en; }
u8 bt_get_emitter_enable_flag(void) { return native_emitter; }
static u32 bt_emitter_cmd_prepare(int cmd, u16 size, u8 *data) {
    if (cmd == USER_CTRL_READ_REMOTE_NAME) {
        assert(native_emitter && encrypted && size == 6 && !memcmp(data, test_addr, 6));
        name_requests++;
    }
    if (cmd == USER_CTRL_START_CONNEC_VIA_ADDR) {
        if (native_acl) return 5; /* The SDK rejects a second page at the ACL limit. */
        assert(native_emitter && size == 6 && !memcmp(data, test_addr, 6));
        dial_requests++;
    }
    return 0;
}
static u32 bt_cmd_prepare_for_addr(u8 *addr, int cmd, u16 len, u8 *data) {
    assert(in_disconnect_worker); /* Blocking preparers cannot run on btstack. */
    assert(!memcmp(addr, test_addr, 6) && len == 0 && !data);
    assert(cmd == USER_CTRL_CONNECTION_CANCEL || cmd == USER_CTRL_DISCONNECTION_HCI);
    assert(cmd == (disconnect_job.cancel_page ? USER_CTRL_CONNECTION_CANCEL
                                             : USER_CTRL_DISCONNECTION_HCI));
    addressed_disconnects++;
    return native_disconnect_result;
}
static u32 bt_cmd_prepare(int cmd, u16 size, u8 *data) {
    assert(cmd != USER_CTRL_START_CONNEC_VIA_ADDR); /* Ordinary paging is the regression. */
    return 0;
}
static void *btstack_get_conn_device(u8 *addr) {
    assert(!memcmp(addr, test_addr, 6));
    return native_acl ? &native_config : NULL;
}
u8 l2cap_search_channel_exist_via_psm(u16 psm) {
    assert(psm == 0x0019);
    return native_avdtp;
}
int a2dp_send_cmd(u8 *addr, int cmd) {
    assert(!memcmp(addr, test_addr, 6) && cmd == 50);
    assert(native_acl && encrypted && !native_avdtp && native_emitter);
    assert(native_config.support_profile == 0x23);
    source_requests++;
    return native_a2dp_result;
}
static u16 bt_get_curr_channel_state_for_addr(u8 *addr) {
    assert(!memcmp(addr, test_addr, 6));
    return native_channels;
}
static void bt_emitter_send_media_toggle(u8 *addr, u8 en) {
    assert(!memcmp(addr, test_addr, 6));
    if (en) media_starts++;
}
static void delete_link_key(u8 *addr, u8 id) {}
static int bt_a2dp_source_init(void *buf, u16 len, int enable) {
    assert(!buf && len == 0 && enable == 1);
    return 0;
}
static void bt_set_emitter_pin_code_flag(u8 value) { assert(value == 0); }
static void bt_set_disable_hfp_ag_flag(u8 flag) { calls_disabled = flag; }
static int bt_hfp_ag_buf_init(void *buf, int len, int enable) {
    assert(!buf && !len && enable && calls_disabled);
    ag_initialized = 1;
    return 0;
}
u8 hfp_ag_get_battery_level(u8 *addr) {
    assert(ag_initialized && (native_channels & HFP_AG_CH));
    assert(!memcmp(addr, test_addr, 6));
    return battery_level;
}
static void bt_inquiry_result_handle_register(u8 (*cb)(char *, u8, u8 *, u32, char)) {
    inquiry_cb = cb;
}
static void bt_read_remote_name_handle_register(void (*cb)(u8, u8 *, u8 *)) { name_cb = cb; }
int a2dp_sbc_encoder_init(void *param) { assert(!param); stops++; return 0; }
void *a2dp_sbc_encoder_get_param(u8 *addr) { return &native_config; }
static u32 preferred_format = USBPODS_PCM_DEFAULT;
#if USBPODS_LHDC_SOURCE
static u8 native_lhdc_target;
u8 usbpods_lhdc_source_target(const u8 *addr) {
    assert(!memcmp(addr, test_addr, 6));
    return native_lhdc_target;
}
u32 usbpods_lhdc_source_bitrate(const u8 *addr) {
    /* This simulated sink clamps every target to 400 kbps. */
    return usbpods_lhdc_source_target(addr) ? 400000 : 0;
}
u32 usbpods_lhdc_source_format(const u8 *addr) { return native_lhdc_target ? USBPODS_PCM_DEFAULT : 0; }
void usbpods_codec_negotiated_lhdc(u32 format, u32 bitrate) {
    assert(format == USBPODS_PCM_DEFAULT && bitrate == 400000);
}
#endif
#if USBPODS_LDAC_SOURCE
static u32 native_ldac_format;
static unsigned ldac_negotiations;
u32 usbpods_ldac_source_format(const u8 *addr) {
    assert(!memcmp(addr, test_addr, 6));
    return native_ldac_format;
}
void usbpods_codec_negotiated_ldac(u32 format, u32 bitrate) {
    assert(format == native_ldac_format);
    const u32 normal[] = {990000,660000,330000};
    const u32 family44[] = {909000,606000,303000};
    assert(bitrate == (USBPODS_PCM_RATE(format) == 44100 ? family44 : normal)[cfg.ldac_quality]);
    ldac_negotiations++;
}
#endif
int usbpods_settings_option(u8 op, u8 value, u8 extra) {
    if (op == USBPODS_CMD_RF_SWITCH) {
        if (value > 1) return USBPODS_INVALID;
        cfg.encoder_modes = (cfg.encoder_modes & ~4u) | (value << 2);
    } else if (op == USBPODS_CMD_TX_POWER) {
        if (value > USBPODS_TX_POWER_MAX && value != USBPODS_TX_POWER_AUTO) return USBPODS_INVALID;
        cfg.encoder_modes = (cfg.encoder_modes & 0x0f) | ((value + 1) << 4);
    } else if (op == USBPODS_CMD_LHDC_RATE) {
        if (value < USBPODS_LHDC_RATE_256 || value > USBPODS_LHDC_RATE_1000) return USBPODS_INVALID;
        cfg.lhdc_rate = value;
    } else if (op == USBPODS_CMD_LDAC_MODE) {
        if (value > 1) return USBPODS_INVALID;
        cfg.encoder_modes = (cfg.encoder_modes & ~1u) | value;
    } else if (op == USBPODS_CMD_LDAC_QUALITY) {
        if (value > 2) return USBPODS_INVALID;
        cfg.ldac_quality = value;
    } else if (op == USBPODS_CMD_LHDC_MODE) {
        if (value > 1) return USBPODS_INVALID;
        cfg.encoder_modes = (cfg.encoder_modes & ~2u) | (value ? 2u : 0u);
    } else {
        assert(0);
    }
    return USBPODS_OK;
}
int usbpods_codec_negotiated(void *param) { return 0; }
u32 usbpods_audio_preferred_format(void) { return preferred_format; }
void usbpods_codec_log(const char *name) {}
void usbpods_codec_get(struct usbpods_audio_snapshot *out) { memset(out, 0, sizeof(*out)); }
void usbpods_codec_clear(void) {}
void usbpods_control_tick(void) {}
void usbpods_settings_clear_slot(u8 slot) { memset(&cfg.slots[slot], 0, sizeof(cfg.slots[slot])); }
void usbpods_settings_swap(void) {
    struct usbpods_slot old = cfg.slots[0]; cfg.slots[0] = cfg.slots[1]; cfg.slots[1] = old;
    cfg.slot ^= 1;
}
void usbpods_settings_get(struct usbpods_settings *out) { *out = cfg; }
void usbpods_settings_select(u8 slot) { cfg.slot = slot; }
void usbpods_settings_clear(void) { memset(&cfg, 0, sizeof(cfg)); }
int usbpods_slot_valid(const struct usbpods_slot *slot) {
    return memcmp(slot->addr, "\0\0\0\0\0\0", 6) != 0;
}
void usbpods_settings_remember(u8 slot, const u8 *addr, const char *name) {
    remembered++;
    memcpy(cfg.slots[slot].addr, addr, 6);
    snprintf(cfg.slots[slot].name, USBPODS_NAME_LEN, "%s", name);
}
void usbpods_console_input(u8 key) {}
void usbpods_usb_key(u16 key) {}
static int audio_streaming;
static u8 led_on;
int usbpods_audio_streaming(void) { return audio_streaming; }
static int pump_calls;
#if USBPODS_LHDC_SOURCE
static int publish_while_pumping;
#endif
void usbpods_audio_pump(void *arg) {
    pump_calls++;
#if USBPODS_LHDC_SOURCE
    if (publish_while_pumping) {
        usbpods_bt_media_ready();
        usbpods_bt_media_ready();
    }
#endif
}
void usbpods_led_set(u8 on) { led_on = on; }
static int gpio_set_pull_up(int pin, int v) { return 0; }
static int gpio_set_pull_down(int pin, int v) { return 0; }
static int gpio_set_die(int pin, int v) { return 0; }
static int rf_level, rf_calls, rf_fail, rf_read_mismatch, rf_input_mode;
static int gpio_direction_output(int pin, int v) {
    assert(pin == TCFG_RF_SWITCH_IO && (v == 0 || v == 1));
    rf_calls++;
    if (rf_fail) return -1;
    rf_level = v;
    u32 mask = BIT(pin);
    if (v ^ rf_read_mismatch) port_a.OUT |= mask;
    else port_a.OUT &= ~mask;
    if (rf_input_mode) port_a.DIR |= mask;
    else port_a.DIR &= ~mask;
    return 0;
}
static int power_calls, last_power;
static void bredr_set_fix_pwr(u8 level) { power_calls++; last_power = level; }
static int link_power_calls, link_power;
void lmp_set_fix_power(u8 *addr, u8 level) {
    assert(native_acl && linked && !disconnecting);
    assert(!memcmp(addr, test_addr, 6));
    assert(level <= 10 && level == (last_power == 255 ? 10 : last_power));
    link_power_calls++;
    link_power = level;
}
static void bt_max_pwr_set(int a, int b, int c, int d) { assert(a==10 && b==6 && c==6 && d==10); }
static void bt_set_user_ctrl_conn_num(u8 n) {}
static void set_bt_data_rate_acl_3mbs_mode(u8 n) {}
static void bt_set_page_timeout_value(u16 ms) {}
static void bt_set_super_timeout_value(u16 ms) {}
static void bt_set_simple_pair_param(u8 a, u8 b, u8 c) {}
static void lmp_set_sniff_disable(void) {}
static void bt_change_hci_class_type(u32 cls) {}
static int btstack_init(void) { return 0; }
static u16 sys_timer_add(void *arg, void (*cb)(void *), u32 ms) { return 1; }
static void emit(u8 from, u8 type, u32 value) {
    struct queued_bt_event *e = calloc(1, sizeof(*e));
    e->from = from;
    e->event.event = type;
    e->event.value = value;
    memcpy(e->event.args, test_addr, 6);
    event_dispatch(e);
}
static void test_pump_dispatch(void)
{
    assert(!ready && !pump_queued);
    pump_tick(NULL);
    assert(!pump_posts);
    ready = 1;
    fail_pump_post = 1;
#if USBPODS_LHDC_SOURCE
    usbpods_bt_media_ready();
#else
    pump_tick(NULL);
#endif
    assert(pump_posts == 1 && !pump_queued);
    fail_pump_post = 0;
    pump_tick(NULL); /* Backstop when queue posting failed. */
    pump_tick(NULL);
    assert(pump_posts == 2 && pump_queued);
#if USBPODS_LHDC_SOURCE
    usbpods_bt_media_ready(); /* Worker and timer coalesce on one queued callback. */
    assert(pump_posts == 2);
    publish_while_pumping = 1;
    pump_dispatch(NULL);
    publish_while_pumping = 0;
    assert(pump_calls == 1 && pump_posts == 2 && !pump_queued);
    pump_tick(NULL);
    assert(pump_posts == 3 && pump_queued);
#endif
    pump_dispatch(NULL);
    assert(!pump_queued);
    ready = 0;
}
#if USBPODS_LHDC_SOURCE
static void test_lhdc_reconnect(void) {
    int dials = dial_requests;
    int disconnects = addressed_disconnects;
    int starts = media_starts;
    preferred_format = USBPODS_PCM_DEFAULT;
    native_acl = 1;
    emit(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, 0);
    emit(BT_EVENT_FROM_CON, BT_STATUS_CONN_A2DP_CH, A2DP_SOURCE_MEDIA_CHANNELS);
    assert(channel_open && playback && media_starts == ++starts);
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_RATE, USBPODS_LHDC_RATE_256, 0) == USBPODS_OK);
    assert(cfg.lhdc_rate == USBPODS_LHDC_RATE_256 && !disconnecting); /* SBC stays up. */
    emit(BT_EVENT_FROM_CON, BT_STATUS_DISCON_A2DP_CH, 0);
    native_lhdc_target = cfg.lhdc_rate; /* SEP created before the next SET. */
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_RATE, USBPODS_LHDC_RATE_400, 0) == USBPODS_OK);
    assert(!disconnecting && addressed_disconnects == disconnects);
    emit(BT_EVENT_FROM_CON, BT_STATUS_CONN_A2DP_CH, A2DP_SOURCE_MEDIA_CHANNELS);
    assert(disconnecting && addressed_disconnects == disconnects + 1 && media_starts == starts);
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_RATE, USBPODS_LHDC_RATE_500, 0) == USBPODS_OK);
    assert(addressed_disconnects == disconnects + 1 && cfg.lhdc_rate == USBPODS_LHDC_RATE_500);
    playback_dispatch((void *)(uintptr_t)1);
    emit(BT_EVENT_FROM_CON, BT_STATUS_FIRST_DISCONNECT, 0);
    assert(dial_requests == dials && media_starts == starts); /* Wait for HCI, no stale START. */
    cfg.slot ^= 1; /* The saved slot can differ from the actual peer. */
    native_acl = 0;
    emit(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, 0);
    assert(connecting && dial_requests == dials + 1 && !memcmp(peer, test_addr, 6));
    native_acl = 1;
    native_lhdc_target = cfg.lhdc_rate; /* New AVDTP session snapshots the newest preset. */
    emit(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, 0);
    emit(BT_EVENT_FROM_CON, BT_STATUS_CONN_A2DP_CH, A2DP_SOURCE_MEDIA_CHANNELS);
    assert(!disconnecting && media_starts == ++starts); /* No loop at actual 400 kbps. */
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_RATE, USBPODS_LHDC_RATE_500, 0) == USBPODS_OK);
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_RATE, 6, 0) == USBPODS_INVALID);
    assert(addressed_disconnects == disconnects + 1);
    playback_dispatch(NULL); /* Changing target also reconnects an idle LHDC link. */
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_RATE, USBPODS_LHDC_RATE_900, 0) == USBPODS_OK);
    struct usbpods_bt_snapshot view;
    usbpods_bt_get(&view);
    assert(view.disconnecting && addressed_disconnects == disconnects + 2);
    assert(usbpods_bt_control(2, 0, 0) == USBPODS_OK); /* Explicit disconnect cancels auto-page. */
    native_acl = 0;
    emit(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, 0);
    assert(!connecting && dial_requests == dials + 1 && !retry_at);
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_RATE, USBPODS_LHDC_RATE_1000, 0) == USBPODS_OK);
    assert(!connecting && !searching && cfg.lhdc_rate == USBPODS_LHDC_RATE_1000);
    /* Offline mode changes save; an active LHDC link reconnects once. */
    cfg.encoder_modes = 1; /* LDAC mode must survive LHDC changes. */
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_MODE,1,0)==USBPODS_OK);
    assert(USBPODS_LHDC_MODE(cfg)==1&&USBPODS_LDAC_MODE(cfg)==1&&!connecting);
    memcpy(peer,test_addr,6); /* Planned outgoing peer for this new ACL. */
    native_acl=1;native_lhdc_target=cfg.lhdc_rate;
    emit(BT_EVENT_FROM_HCI,HCI_EVENT_CONNECTION_COMPLETE,0);
    emit(BT_EVENT_FROM_CON,BT_STATUS_CONN_A2DP_CH,A2DP_SOURCE_MEDIA_CHANNELS);
    int before_disconnects=addressed_disconnects, before_dials=dial_requests;
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_MODE,1,0)==USBPODS_OK);
    assert(addressed_disconnects==before_disconnects);
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_MODE,0,0)==USBPODS_OK);
    assert(disconnecting&&addressed_disconnects==before_disconnects+1);
    assert(USBPODS_LDAC_MODE(cfg)==1&&USBPODS_LHDC_MODE(cfg)==0);
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_MODE,1,0)==USBPODS_OK);
    assert(addressed_disconnects==before_disconnects+1);
    native_acl=0;emit(BT_EVENT_FROM_HCI,HCI_EVENT_DISCONNECTION_COMPLETE,0);
    assert(connecting&&dial_requests==before_dials+1&&!memcmp(peer,test_addr,6));
    assert(USBPODS_LHDC_MODE(cfg)==1);
    assert(usbpods_bt_control(2,0,0)==USBPODS_OK);
    emit(BT_EVENT_FROM_HCI,HCI_EVENT_DISCONNECTION_COMPLETE,0);
    assert(!connecting&&!retry_at);
    puts("PASS: LHDC rate reconnect waits for HCI, preserves peer/playback, "
         "coalesces targets and leaves SBC/offline links alone");
}
#endif
#if USBPODS_LDAC_SOURCE
static void test_ldac_reconnect(void) {
    /* Start this independent scenario after either existing codec variant. */
    retry_enabled = next_action = 0;
    native_acl = native_avdtp = 0;
    native_channels = 0;
    after_disconnect();
    assert(!linked && !channel_open && !connecting && !disconnecting);
#if USBPODS_LHDC_SOURCE
    native_lhdc_target = 0;
#endif
    preferred_format = USBPODS_PCM_DEFAULT;
    native_ldac_format = 0;
    cfg.encoder_modes = cfg.ldac_quality = 0;
    int dials = dial_requests, disconnects = addressed_disconnects, starts = media_starts;
    assert(usbpods_bt_control(USBPODS_CMD_LDAC_QUALITY,1,0) == USBPODS_OK);
    assert(cfg.ldac_quality == 1 && addressed_disconnects == disconnects && dial_requests == dials);
    assert(usbpods_bt_control(USBPODS_CMD_LDAC_MODE,2,0) == USBPODS_INVALID);
    assert(usbpods_bt_control(USBPODS_CMD_LDAC_QUALITY,3,0) == USBPODS_INVALID);
    memcpy(peer,test_addr,6);
    native_acl = native_avdtp = 1;
    native_channels = A2DP_SOURCE_MEDIA_CHANNELS;
    playback = 1;
    emit(BT_EVENT_FROM_HCI,HCI_EVENT_CONNECTION_COMPLETE,0);
    emit(BT_EVENT_FROM_CON,BT_STATUS_CONN_A2DP_CH,A2DP_SOURCE_MEDIA_CHANNELS);
    assert(channel_open && media_starts == ++starts);
    /* Changing saved LDAC options on a live SBC connection leaves it up. */
    assert(usbpods_bt_control(USBPODS_CMD_LDAC_MODE,1,0) == USBPODS_OK);
    assert(!disconnecting && addressed_disconnects == disconnects);
    emit(BT_EVENT_FROM_CON,BT_STATUS_DISCON_A2DP_CH,0);
    native_ldac_format = USBPODS_PCM_FORMAT(44100,24);
    preferred_format = native_ldac_format;
    usbpods_codec_requested_format(USBPODS_CODEC_LDAC);
    emit(BT_EVENT_FROM_CON,BT_STATUS_CONN_A2DP_CH,A2DP_SOURCE_MEDIA_CHANNELS);
    assert(ldac_negotiations == 1 && media_starts == ++starts);
    assert(usbpods_bt_control(USBPODS_CMD_LDAC_MODE,1,0) == USBPODS_OK);
    assert(!disconnecting && addressed_disconnects == disconnects);
    assert(usbpods_bt_control(USBPODS_CMD_LDAC_QUALITY,2,0) == USBPODS_OK);
    assert(disconnecting && next_action == 'r' && addressed_disconnects == disconnects + 1);
    assert(usbpods_bt_control(USBPODS_CMD_LDAC_MODE,0,0) == USBPODS_OK);
    assert(addressed_disconnects == disconnects + 1 && USBPODS_LDAC_MODE(cfg) == 0);
    emit(BT_EVENT_FROM_CON,BT_STATUS_FIRST_DISCONNECT,0);
    assert(linked && next_action == 'r' && dial_requests == dials);
    cfg.slot ^= 1;
    native_acl = native_avdtp = 0;
    native_channels = 0;
    emit(BT_EVENT_FROM_HCI,HCI_EVENT_DISCONNECTION_COMPLETE,0);
    assert(connecting && dial_requests == dials + 1 && !memcmp(peer,test_addr,6));
    assert(!ldac_requested_format);
    native_acl = native_avdtp = 1;
    native_channels = A2DP_SOURCE_MEDIA_CHANNELS;
    usbpods_codec_requested_format(USBPODS_CODEC_LDAC);
    emit(BT_EVENT_FROM_HCI,HCI_EVENT_CONNECTION_COMPLETE,0);
    emit(BT_EVENT_FROM_CON,BT_STATUS_CONN_A2DP_CH,A2DP_SOURCE_MEDIA_CHANNELS);
    assert(!disconnecting && ldac_negotiations == 2 && media_starts == ++starts);
    /* Depth/rate changes request a rebuild even if rate remains at 44.1k. */
    struct usbpods_audio_snapshot live = {
        .codec = USBPODS_CODEC_LDAC, .rate = 44100, .bits = 24,
    };
    preferred_format = USBPODS_PCM_FORMAT(44100,16);
    assert(reconnect_for_usb_format(&live));
    assert(disconnecting && addressed_disconnects == disconnects + 2);
    assert(usbpods_bt_control(2,0,0) == USBPODS_OK);
    native_acl = native_avdtp = 0; native_channels = 0;
    emit(BT_EVENT_FROM_HCI,HCI_EVENT_DISCONNECTION_COMPLETE,0);
    assert(!connecting && dial_requests == dials + 1 && !retry_at && !ldac_requested_format);
    assert(usbpods_bt_control(USBPODS_CMD_LDAC_MODE,1,0) == USBPODS_OK);
    assert(!connecting && !searching);
    puts("PASS: LDAC OPEN bitrate, mode/quality reconnect, HCI ordering, latest settings, "
         "peer retention, USB depth changes and manual disconnect cancellation");
}
#endif
static void test_disconnect_dispatch(void) {
    disconnect_result_poll();
    assert(!disconnect_job.state);
    memcpy(peer, test_addr, 6);
    linked = 1; connecting = disconnecting = 0;
    int before = addressed_disconnects;
    fail_disconnect_post = 1;
    disconnect_peer('r');
    assert(!disconnecting && !disconnect_job.state && !next_action && control_result == -1);
    assert(addressed_disconnects == before);
    fail_disconnect_post = 0;
    defer_disconnect = 1;
    linked = 0; connecting = 1;
    disconnect_peer(0);
    assert(disconnecting && disconnect_job.state == 1 && disconnect_job.cancel_page);
    assert(addressed_disconnects == before);
    /* The worker uses the copied address even if the live peer changes. */
    memset(peer, 0, 6);
    in_disconnect_worker = 1;
    disconnect_worker(NULL);
    in_disconnect_worker = 0;
    assert(addressed_disconnects == before + 1);
    disconnecting = 0; connecting = 0;
    disconnect_result_poll();
    assert(!disconnect_job.state);
    memcpy(peer, test_addr, 6); linked = 1;
    defer_disconnect = 0;
    native_disconnect_result = 27;
    disconnect_peer('r');
    assert(disconnecting && disconnect_job.state == 2);
    disconnect_result_poll();
    assert(!disconnecting && !next_action && control_result == 27);
    native_disconnect_result = 0;
    puts("PASS: asynchronous disconnect, page/ACL command selection, copied peer, "
         "queue rejection and native preparation failure");
}
int main(void) {
    test_pump_dispatch();
    cfg.boot_connect = 1;
    cfg.encoder_modes = 0x64;
    assert(usbpods_bt_init() == 0);
    assert(rf_level == TCFG_RF_SWITCH_INTERNAL);
    assert(port_a.IN == 0 && rf_switch_output() == TCFG_RF_SWITCH_INTERNAL);
    assert(usbpods_bt_control(USBPODS_CMD_RF_SWITCH, 0, 0) == USBPODS_NOT_READY);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 0, 0) == USBPODS_NOT_READY);
    assert(power_calls == 0);
    emit(BT_EVENT_FROM_CON, BT_STATUS_INIT_OK, 0);
    assert(power_calls == 1 && last_power == 5);
    assert(usbpods_bt_control(USBPODS_CMD_RF_SWITCH, 0, 0) == USBPODS_OK);
    assert(rf_level == TCFG_RF_SWITCH_EXTERNAL && !USBPODS_RF_SWITCH(cfg));
    assert(usbpods_tx_power(&cfg) == 5);
    int before_rf = rf_calls;
    assert(usbpods_bt_control(USBPODS_CMD_RF_SWITCH, 2, 0) == USBPODS_INVALID);
    assert(rf_calls == before_rf);
    rf_fail = 1;
    assert(usbpods_bt_control(USBPODS_CMD_RF_SWITCH, 1, 0) == USBPODS_FAILED);
    assert(!USBPODS_RF_SWITCH(cfg) && rf_level == TCFG_RF_SWITCH_EXTERNAL);
    rf_fail = 0; rf_read_mismatch = 1;
    assert(usbpods_bt_control(USBPODS_CMD_RF_SWITCH, 1, 0) == USBPODS_FAILED);
    assert(!USBPODS_RF_SWITCH(cfg));
    rf_read_mismatch = 0;
    assert(rf_level == TCFG_RF_SWITCH_EXTERNAL);
    rf_input_mode = 1;
    assert(usbpods_bt_control(USBPODS_CMD_RF_SWITCH, 1, 0) == USBPODS_FAILED);
    assert(rf_switch_output() == -1 && snapshot.rf_switch == 0);
    assert(!USBPODS_RF_SWITCH(cfg));
    rf_input_mode = 0;
    assert(usbpods_bt_control(USBPODS_CMD_RF_SWITCH, 0, 0) == USBPODS_OK);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 11, 0) == USBPODS_INVALID);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 5, 0) == USBPODS_OK);
    assert(power_calls == 1);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 0, 0) == USBPODS_OK);
    assert(power_calls == 2 && last_power == 0);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 255, 0) == USBPODS_OK);
    assert(power_calls == 3 && last_power == 255);
    assert(ready && native_emitter && searching && inquiry_cb);
    tick_dispatch(NULL);
    assert(led_on);
    tick_dispatch(NULL);
    assert(!led_on); /* Pairing still fast-blinks. */
    native_emitter = 0; /* Ensure selection itself establishes the Source role. */
    assert(inquiry_cb("MOONDROP EDGE 2", 15, (u8 *)test_addr, 0x240404, -38) == 0);
    assert(native_emitter && pair_selected && waiting_candidate_page && !connecting && !linked);
    assert(dial_requests == 0); /* No page before inquiry cancellation completes. */
    emit(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, 0);
    assert(connecting && !searching && !waiting_candidate_page && dial_requests == 1);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 0, 0) == USBPODS_BUSY);
    assert(!link_power_calls && power_calls == 3 && usbpods_tx_power(&cfg) == 255);
    native_acl = 1;
    emit(BT_EVENT_FROM_HCI, HCI_EVENT_CONNECTION_COMPLETE, 0);
    assert(linked && !channel_open && !remembered);
    ticks = 23;
    tick_dispatch(NULL);
    assert(led_on);
    tick_dispatch(NULL);
    assert(led_on);
    tick_dispatch(NULL);
    assert(!led_on); /* ACL alone is still connecting, not A2DP-ready. */
    ticks = 20;
    profile_poll();
    command_dispatch((void *)(uintptr_t)'c');
    assert(source_requests == 0);
    emit(BT_EVENT_FROM_CON, BT_STATUS_ENCRY_COMPLETE, 0xaa);
    assert(encrypted && !channel_open && profile_due == 40);
    assert(name_cb && name_requests == 1);
    struct queued_peer_name *resolved = calloc(1, sizeof(*resolved));
    memcpy(resolved->addr, test_addr, 6);
    resolved->status = 4; /* SDK accepted the command, then the controller failed. */
    peer_name_dispatch(resolved);
    assert(!strcmp(peer_name, "MOONDROP EDGE 2") && !remembered);
    request_peer_name();
    assert(name_requests == 1); /* duplicate encryption notices don't query again */
    ticks = 39;
    profile_poll();
    assert(source_requests == 0);
    ticks = 40;
    native_acl = 0;
    profile_poll(); /* The active ACL must still exist in the SDK. */
    native_acl = 1;
    native_avdtp = 1;
    profile_poll(); /* No second AVDTP request while native SDP opens it. */
    assert(source_requests == 0);
    native_avdtp = 0;
    native_emitter = 0;
    native_config.support_profile = 3; /* SDK may reload old capabilities during pairing. */
    native_a2dp_result = -1000;
    profile_poll();
    assert(source_requests == 1 && native_emitter && profile_result == -1000);
    native_a2dp_result = 0;
    ticks = 100; profile_poll();
    request_peer_name();
    assert(name_requests == 1);
    ticks = 160; profile_poll();
    request_peer_name();
    assert(name_requests == 2);
    resolved = calloc(1, sizeof(*resolved));
    memcpy(resolved->addr, test_addr, 6);
    strcpy(resolved->name, "MOONDROP EDGE 2");
    peer_name_dispatch(resolved);
    ticks = 220; profile_poll();
    assert(source_requests == 3 && dial_requests == 1 && !remembered);
    ticks = 420; profile_poll();
    assert(profile_timed_out && source_requests == 3);
    command_dispatch((void *)(uintptr_t)'c');
    assert(!profile_timed_out && source_requests == 4);
    emit(BT_EVENT_FROM_CON, BT_STATUS_CONN_A2DP_CH, A2DP_CH);
    assert(!channel_open && !remembered);
    playback_dispatch((void *)(uintptr_t)1);
    native_channels = A2DP_SRC_CH;
    native_avdtp = 1;
    ticks += PROFILE_RETRY_TICKS;
    profile_poll(); /* Source signaling alone cannot start media. */
    assert(!channel_open && !remembered && !media_starts && source_requests == 4);
    native_channels |= A2DP_CH;
    profile_poll(); /* Channel polling catches a missing media event. */
    assert(channel_open && remembered == 1 && media_starts == 1 && name_requests == 2);
    /* The public override alone never changes an existing WL83 ACL. */
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 0, 0) == USBPODS_OK);
    assert(link_power_calls == 1 && link_power == 0 && last_power == 0);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 7, 0) == USBPODS_OK);
    assert(link_power_calls == 2 && link_power == 7 && last_power == 7);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 11, 0) == USBPODS_INVALID);
    assert(link_power_calls == 2 && last_power == 7);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 255, 0) == USBPODS_OK);
    assert(link_power_calls == 3 && link_power == 10 && last_power == 255);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 255, 0) == USBPODS_OK);
    assert(link_power_calls == 4 && link_power == 10 && last_power == 255);
    assert(channel_open && playback && !disconnecting && !addressed_disconnects);
    assert(usbpods_bt_control(USBPODS_CMD_RF_SWITCH, 1, 0) == USBPODS_OK);
    assert(rf_level == TCFG_RF_SWITCH_INTERNAL && USBPODS_RF_SWITCH(cfg));
    assert(snapshot.rf_switch == 2);
    assert(usbpods_tx_power(&cfg) == 255 && channel_open && !disconnecting);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 255, 0) == USBPODS_OK);
    assert(USBPODS_RF_SWITCH(cfg));
    assert(usbpods_bt_control(USBPODS_CMD_RF_SWITCH, 0, 0) == USBPODS_OK);
    assert(snapshot.rf_switch == 1);
    struct usbpods_bt_snapshot battery_view;
    publish_snapshot();
    usbpods_bt_get(&battery_view);
    assert(battery_view.battery_percent == 0xff);
    native_channels |= HFP_AG_CH;
    profile_poll();
    const u8 levels[] = {0xff, 0, 9, 10, 6};
    const u8 percents[] = {0xff, 10, 100, 0xff, 70};
    for (size_t i = 0; i < ARRAY_SIZE(levels); i++) {
        battery_level = levels[i];
        publish_snapshot();
        usbpods_bt_get(&battery_view);
        assert(battery_view.battery_percent == percents[i]);
    }
    native_channels &= ~HFP_AG_CH;
    profile_poll();
    publish_snapshot();
    usbpods_bt_get(&battery_view);
    assert(battery_view.battery_percent == 0xff);
    native_channels |= HFP_AG_CH;
    profile_poll();
    resolved = calloc(1, sizeof(*resolved));
    memcpy(resolved->addr, test_addr, 6);
    strcpy(resolved->name, "MOONDROP EDGE 2 renamed");
    peer_name_dispatch(resolved);
    assert(!strcmp(cfg.slots[0].name, "MOONDROP EDGE 2 renamed"));
    remembered = 1; /* subsequent assertions track connection saves, not name refresh */
    assert(!memcmp(cfg.slots[0].addr, test_addr, 6));
    emit(BT_EVENT_FROM_CON, BT_STATUS_CONN_A2DP_CH, native_channels);
    profile_poll();
    assert(remembered == 1 && media_starts == 1); /* No duplicate START/save. */
    tick_dispatch(NULL);
    assert(led_on);
    audio_streaming = 1;
    for (int i = 0; i < 20; i++) { /* Cover the former one-second blink cycle. */
        tick_dispatch(NULL);
        assert(led_on);
    }
    audio_streaming = 0;
    tick_dispatch(NULL);
    assert(led_on);
    puts("PASS: connected LED stays on before, during and after streaming");
    const struct usbpods_audio_snapshot sbc = {.codec = USBPODS_CODEC_SBC, .rate = 48000, .bits = 16};
    usbpods_codec_requested_format(USBPODS_CODEC_SBC);
    preferred_format = USBPODS_PCM_FORMAT(48000, 24);
    assert(!reconnect_for_usb_format(&sbc)); /* Bit depth alone cannot change SBC. */
    preferred_format = USBPODS_PCM_FORMAT(96000, 24);
    int previous_stops = stops;
    defer_disconnect = 1;
    assert(reconnect_for_usb_format(&sbc));
    assert(disconnecting && next_action == 'r' && !addressed_disconnects);
    publish_snapshot();
    usbpods_bt_get(&battery_view);
    assert(battery_view.battery_percent == 0xff);
    assert(disconnect_job.state == 1 && !disconnect_job.cancel_page);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 4, 0) == USBPODS_OK);
    assert(last_power == 4 && link_power_calls == 5);
    assert(usbpods_bt_control(USBPODS_CMD_TX_POWER, 255, 0) == USBPODS_OK);
    assert(last_power == 255 && link_power_calls == 5);
    assert(stops == previous_stops + 1);
    int previous_pumps = pump_calls;
    pump_tick(NULL);
    assert(pump_queued);
    pump_dispatch(NULL);
    assert(pump_calls == previous_pumps && !pump_queued);
    /* Duplicate notifications during teardown neither stop nor disconnect again. */
    assert(!reconnect_for_usb_format(&sbc));
    assert(stops == previous_stops + 1 && !addressed_disconnects);
    /* btstack returns before the native preparer runs on app_core. */
    in_disconnect_worker = 1;
    disconnect_worker(NULL);
    in_disconnect_worker = 0;
    defer_disconnect = 0;
    assert(addressed_disconnects == 1 && disconnect_job.state == 2);
    disconnect_result_poll();
    assert(disconnecting && !disconnect_job.state);
    emit(BT_EVENT_FROM_CON, BT_STATUS_FIRST_DISCONNECT, 0);
    assert(linked && next_action == 'r' && dial_requests == 1);
    native_acl = native_avdtp = 0;
    native_channels = 0;
    emit(BT_EVENT_FROM_HCI, HCI_EVENT_DISCONNECTION_COMPLETE, 0);
    assert(!linked && connecting && dial_requests == 2);
    assert(!encrypted && !profile_due && !channel_mask);
    assert(!memcmp(peer, test_addr, 6) && usb_reconnect_format == USBPODS_PCM_FORMAT(96000, 16));
    /* A manual web scan never silently pages the first result. */
    native_acl = 0;
    retry_enabled = 0;
    next_action = 0;
    after_disconnect();
    assert(usbpods_bt_control(16, 0, 0) == USBPODS_OK);
    int previous_dials = dial_requests;
    assert(searching && scan_only);
    assert(inquiry_cb("MOONDROP EDGE 2", 15, (u8 *)test_addr, 0x240404, -25) == 0);
    assert(scan_count == 1 && searching && !waiting_candidate_page);
    assert(usbpods_bt_control(1, 0, 0) == USBPODS_BUSY); /* scan-only is not a Page */
    assert(dial_requests == previous_dials);
    struct usbpods_bt_snapshot view;
    usbpods_bt_get(&view);
    assert(view.scan_count == 1 && view.scan[0].rssi == -25 && view.searching);
    assert(usbpods_bt_control(15, 1, 0) == USBPODS_INVALID);
    assert(usbpods_bt_control(15, 0, 0) == USBPODS_OK);
    assert(waiting_candidate_page && pair_selected && !searching);
    assert(usbpods_bt_control(13, 0, 0) == USBPODS_BUSY); /* slot swap cannot race pending Page */
    assert(dial_requests == previous_dials);
    assert(usbpods_bt_control(15, 0, 0) == USBPODS_OK);
    emit(BT_EVENT_FROM_HCI, HCI_EVENT_INQUIRY_COMPLETE, 0);
    assert(dial_requests == previous_dials + 1 && connecting);
    assert(usbpods_bt_control(1, 0, 0) == USBPODS_OK);
    assert(dial_requests == previous_dials + 1);
#if USBPODS_LHDC_SOURCE
    test_lhdc_reconnect();
#else
    assert(usbpods_bt_control(USBPODS_CMD_LHDC_RATE, USBPODS_LHDC_RATE_400, 0) == USBPODS_UNSUPPORTED);
#endif
#if USBPODS_LDAC_SOURCE
    test_ldac_reconnect();
#endif
    test_disconnect_dispatch();
    native_acl = native_avdtp = 0;
    native_channels = 0;
    retry_enabled = next_action = 0;
    after_disconnect();
    memcpy(cfg.slots[cfg.slot].addr, test_addr, 6);
    previous_dials = dial_requests;
    command_dispatch((void *)(uintptr_t)'t');
    assert(connecting && dial_requests == previous_dials + 1);
    command_dispatch((void *)(uintptr_t)'t');
    assert(disconnecting && !retry_enabled && !next_action);
    command_dispatch((void *)(uintptr_t)'t');
    assert(disconnecting && !next_action && dial_requests == previous_dials + 1);
    disconnect_result_poll();
    after_disconnect();
    native_acl = linked = 1;
    memcpy(peer, test_addr, 6);
    int previous_disconnects = addressed_disconnects;
    command_dispatch((void *)(uintptr_t)'t');
    assert(disconnecting && !next_action && addressed_disconnects == previous_disconnects + 1);
    assert(!memcmp(cfg.slots[cfg.slot].addr, test_addr, 6));
    puts("PASS: emitter page after inquiry, addressed AVDTP on encrypted ACL, "
         "Source role, pending-channel guard, bounded and manual retry, "
         "Source media readiness, save/START deduplication and addressed disconnect");
    return 0;
}
"""

with tempfile.TemporaryDirectory(prefix="usbpods-bt-test-") as directory:
    directory = Path(directory)
    test_c = directory / "test.c"
    test_c.write_text(preamble + header + source + tests)
    executable = directory / "test.exe"
    variants = [(0,0),(1,0)] + ([(0,1),(1,1)] if args.ldac else [])
    for lhdc, ldac in variants:
        subprocess.run([compiler, f"-DUSBPODS_LHDC_SOURCE={lhdc}", f"-DUSBPODS_LDAC_SOURCE={ldac}",
                        "-std=c11", "-O2", "-Wall", "-Wextra",
                        "-Werror", "-Wno-unused-parameter", "-Wno-pointer-to-int-cast",
                        "-Wno-int-to-pointer-cast", str(test_c), "-o", str(executable)], check=True)
        subprocess.run([str(executable)], check=True)
