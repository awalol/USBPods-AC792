#include "app_config.h"
#include "system/includes.h"
#include "btstack/avctp_user.h"
#include "btstack/btstack_task.h"
#include "classic/hci_lmp.h"
#include "btcontroller_modules.h"
#include "event/bt_event.h"
#include "hci_event.h"
#include "gpio.h"
#include "system/spinlock.h"
#include "usbpods.h"

static u8 ready;
static u8 linked;
static u8 searching;
static u8 connecting;
static u8 disconnecting;
static u8 waiting_inquiry_cancel;
static u8 waiting_candidate_page;
static u8 playback;
static u8 channel_open;
static u8 encrypted;
static u8 profile_attempts;
static u8 profile_timed_out;
static u16 channel_mask;
static u32 profile_started;
static u32 profile_due;
static int profile_result;
static u8 next_action;
static u8 retry_enabled;
static u8 retries;
static u8 pair_selected;
static u8 pair_slot;
static u8 peer[6];
static char peer_name[USBPODS_NAME_LEN];
static u32 retry_at;
static u32 page_started;
static u32 ticks;
static u8 pump_queued;
static spinlock_t pump_lock;
static spinlock_t snapshot_lock;
/* The public HCI-disconnect preparer waits for L2CAP to drain. Run it on
 * app_core so btstack can process the very responses it is waiting for. */
static spinlock_t disconnect_lock;
static struct {
    u8 addr[6];
    u8 cancel_page;
    u8 state; /* 0 idle, 1 queued/running, 2 completed */
    int result;
} disconnect_job;
static struct usbpods_bt_snapshot snapshot;
static struct usbpods_scan_entry scan_results[USBPODS_SCAN_COUNT];
static u8 scan_count;
static u8 scan_only;
static u8 name_attempts;
static u8 name_resolved;
static u32 name_requested_at;
static int control_result;
static u32 logged_generation;
static u8 logged_media_open;
static u32 sbc_requested_format;
static u32 usb_reconnect_format;
#if USBPODS_LDAC_SOURCE
static u32 ldac_requested_format;
#endif
#if USBPODS_LHDC_SOURCE
static u32 lhdc_requested_format;
#endif
extern int a2dp_sbc_encoder_init(void *param);
extern void *a2dp_sbc_encoder_get_param(u8 *addr);

/* Internal exports from the bundled WL83 btstack.a. The public command API
 * cannot select both an ACL by address and the emitter role before AVDTP opens. */
struct _stack_config;
extern struct _stack_config *user_stack_configs;
extern u8 bt_get_emitter_enable_flag(void);
extern int a2dp_send_cmd(u8 *addr, int command);
extern u8 l2cap_search_channel_exist_via_psm(u16 psm);
extern u8 hfp_ag_get_battery_level(u8 *addr);

/* WL83 btctrler.a: lmp.c.o looks up a live ACL by native address. */
extern void lmp_set_fix_power(u8 *addr, u8 level);

#define A2DP_CMD_CONNECT 50
#define AVDTP_PSM 0x0019
/* _stack_config.support_profile is a u16 at offset 10 in this SDK. */
#define STACK_SUPPORT_PROFILE_OFFSET 10
#define REMOTE_AUDIO_SINK BIT(5)
#define A2DP_SOURCE_MEDIA_CHANNELS (A2DP_SRC_CH | A2DP_CH)

#define PROFILE_RETRY_TICKS 60  /* 3 seconds; bt_tick runs every 50 ms. */
#define PROFILE_TIMEOUT_TICKS 400
#define PROFILE_ATTEMPTS_MAX 3
#define NAME_RETRY_TICKS 100   /* 5 seconds to allow the controller to reply. */
#define NAME_ATTEMPTS_MAX 2

struct queued_bt_event {
    u8 from;
    struct bt_event event;
};
struct queued_peer_name {
    u8 status;
    u8 addr[6];
    char name[USBPODS_NAME_LEN];
};

static int bt_post(void (*callback)(void *), void *arg)
{
    int msg[] = {(int)callback, 1, (int)arg};
    return os_taskq_post_type("btstack", Q_CALLBACK, ARRAY_SIZE(msg), msg);
}

static void start_pairing(void);
static void connect_slot(void);
static void cancel_search(void);

static void dial_peer(void);
static void request_peer_name(void);
static void disconnect_peer(u8 action);

u32 usbpods_codec_requested_format(u8 codec)
{
    u32 format = usbpods_audio_preferred_format();
#if USBPODS_LDAC_SOURCE
    if (codec == USBPODS_CODEC_LDAC) {
        ldac_requested_format = format;
        return format;
    }
#endif
#if USBPODS_LHDC_SOURCE
    if (codec == USBPODS_CODEC_LHDC) {
        lhdc_requested_format = format;
        return format;
    }
#endif
    sbc_requested_format = format;
    return format;
}

static int reconnect_for_usb_format(const struct usbpods_audio_snapshot *live)
{
    if (!playback || !channel_open || disconnecting || !live->codec) {
        return 0;
    }
    u32 desired = usbpods_audio_preferred_format();
    u32 requested = sbc_requested_format;
#if USBPODS_LDAC_SOURCE
    if (live->codec == USBPODS_CODEC_LDAC) requested = ldac_requested_format;
#endif
#if USBPODS_LHDC_SOURCE
    if (live->codec == USBPODS_CODEC_LHDC) {
        requested = lhdc_requested_format;
    }
#endif
    if (live->codec == USBPODS_CODEC_SBC) {
        /* SBC always takes S16, even when USB delivers S24. */
        desired = USBPODS_PCM_FORMAT(USBPODS_PCM_RATE(desired), 16);
        requested = USBPODS_PCM_FORMAT(USBPODS_PCM_RATE(requested), 16);
    }
    if (desired == requested || desired == USBPODS_PCM_FORMAT(live->rate, live->bits)) {
        usb_reconnect_format = 0;
        return 0;
    }
    if (desired == usb_reconnect_format) {
        return 0;
    }
    printf("USBPods: reconnecting A2DP for USB %uHz/%u-bit\n",
           USBPODS_PCM_RATE(desired), USBPODS_PCM_BITS(desired));
    /* Match codec-setting reconnects: stop the old encoder before HCI
     * teardown, while waiting for the new USB format to be negotiated. */
    a2dp_sbc_encoder_init(NULL);
    disconnect_peer('r');
    if (disconnecting) {
        usb_reconnect_format = desired;
    }
    return disconnecting;
}

#if USBPODS_LHDC_SOURCE
static int reconnect_for_lhdc_rate(u8 target)
{
    if (!channel_open || disconnecting) {
        return 0;
    }
    /* Compare the session's original target, not the bitrate clamped by the
     * peer or the encoder's MTU. SBC and unconfigured sessions return zero. */
    u8 session_target = usbpods_lhdc_source_target(peer);
    if (!session_target || session_target == target) {
        return 0;
    }
    puts("USBPods: LHDC target changed; reconnecting peer\n");
    a2dp_sbc_encoder_init(NULL);
    disconnect_peer('r');
    return disconnecting;
}
#endif

static u8 headset_battery_percent(void)
{
    if (!linked || !channel_open || disconnecting || !(channel_mask & HFP_AG_CH)) {
        return 0xff;
    }
    /* WL83 exposes the raw IPHONEACCEV key 1 value, in ten steps. */
    u8 level = hfp_ag_get_battery_level(peer);
    return level <= 9 ? (level + 1) * 10 : 0xff;
}

static int rf_switch_output(void)
{
    /* This board routes the switch to PA14. Read the driven output latch,
     * since gpio_read() samples IN and is documented for digital input mode. */
    _Static_assert(TCFG_RF_SWITCH_IO / IO_GROUP_NUM == 0, "RF switch must use port A");
    u32 mask = BIT(TCFG_RF_SWITCH_IO % IO_GROUP_NUM);
    if (JL_PORTA->DIR & mask) return -1;
    return !!(JL_PORTA->OUT & mask);
}

static void publish_snapshot(void)
{
    u8 battery = headset_battery_percent();
    int level = rf_switch_output();
    spin_lock(&snapshot_lock);
    snapshot.ready = ready;
    snapshot.rf_switch = level == TCFG_RF_SWITCH_EXTERNAL ? 1 :
                         level == TCFG_RF_SWITCH_INTERNAL ? 2 : 0;
    snapshot.linked = linked;
    snapshot.connecting = connecting || waiting_candidate_page;
    snapshot.searching = searching;
    snapshot.disconnecting = disconnecting;
    snapshot.media_open = channel_open;
    snapshot.battery_percent = battery;
    memcpy(snapshot.addr, peer, sizeof(peer));
    memcpy(snapshot.name, peer_name, sizeof(peer_name));
    snapshot.scan_count = scan_count;
    memcpy(snapshot.scan, scan_results, sizeof(scan_results));
    snapshot.last_result = control_result ? control_result : profile_result;
    snapshot.channels = channel_mask;
    snapshot.profile_timeout = profile_timed_out;
    snapshot.profile_attempts = profile_attempts;
    snapshot.encrypted = encrypted;
    spin_unlock(&snapshot_lock);
}

void usbpods_bt_get(struct usbpods_bt_snapshot *out)
{
    spin_lock(&snapshot_lock);
    *out = snapshot;
    spin_unlock(&snapshot_lock);
}

static void source_role_enable(void)
{
    /* Follow the native emitter example after INIT and at candidate selection.
     * Setting this before btstack_init does not establish a connection's role. */
    lmp_set_sniff_establish_by_remote(1);
    bt_emitter_set_enable_flag(1);
}

static void profile_wait_begin(void)
{
    profile_started = ticks;
    profile_due = ticks + 20; /* Give the native SDP path 1 second first. */
    profile_attempts = profile_timed_out = 0;
    profile_result = 0;
}

static void apply_tx_power(u8 level)
{
    /* WL83's bredr_link_reset_power() is empty. Set the global override
     * first, then refresh the existing link just as edr_link_create does. */
    bredr_set_fix_pwr(level);
    if (linked && !disconnecting && btstack_get_conn_device(peer)) {
        /* 0xff releases the override, but the link takes an absolute level. */
        u8 initial = level == USBPODS_TX_POWER_AUTO ? USBPODS_TX_POWER_MAX : level;
        lmp_set_fix_power(peer, initial);
    }
}

static int apply_rf_switch(u8 internal)
{
    int level = internal ? TCFG_RF_SWITCH_INTERNAL : TCFG_RF_SWITCH_EXTERNAL;
    if (gpio_direction_output(TCFG_RF_SWITCH_IO, level) ||
        rf_switch_output() != level) {
        return USBPODS_FAILED;
    }
    return USBPODS_OK;
}

static void acl_connected(const u8 *addr)
{
    if (!linked) {
        profile_wait_begin();
    }
    linked = 1;
    connecting = 0;
    waiting_candidate_page = 0;
    if (addr) {
        memcpy(peer, addr, sizeof(peer));
    }
    cancel_search();
}

static void peer_name_dispatch(void *arg)
{
    struct queued_peer_name *result = arg;
    if (!result->status && result->name[0]) {
        for (int i = 0; i < scan_count; i++) {
            if (!memcmp(scan_results[i].addr, result->addr, 6)) {
                snprintf(scan_results[i].name, sizeof(scan_results[i].name), "%.*s",
                         (int)sizeof(scan_results[i].name) - 1, result->name);
            }
        }
        publish_snapshot();
    }
    if (!linked || disconnecting || memcmp(result->addr, peer, 6)) {
        free(result);
        return; /* Late responses must not rename a different connection. */
    }
    if (result->status || !result->name[0]) {
        printf("USBPods: remote name unavailable: status=0x%x\n", result->status);
        free(result);
        return;
    }
    name_resolved = 1;
    snprintf(peer_name, sizeof(peer_name), "%s", result->name);
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    for (int i = 0; i < USBPODS_SLOT_COUNT; i++) {
        if (usbpods_slot_valid(&cfg.slots[i]) && !memcmp(cfg.slots[i].addr, peer, 6) &&
            strcmp(cfg.slots[i].name, peer_name)) {
            usbpods_settings_remember(i, peer, peer_name);
        }
    }
    publish_snapshot();
    printf("USBPods: remote name resolved: %s\n", peer_name);
    if (channel_open) usbpods_codec_log(peer_name);
    free(result);
}

static void peer_name_result(u8 status, u8 *addr, u8 *name)
{
    if (!addr) return;
    struct queued_peer_name *result = calloc(1, sizeof(*result));
    if (!result) {
        puts("USBPods: remote name event allocation failed\n");
        return;
    }
    result->status = status;
    memcpy(result->addr, addr, 6);
    if (!status && name) {
        unsigned int len = 0;
        while (len < sizeof(result->name) - 1 && name[len]) len++;
        memcpy(result->name, name, len);
    }
    if (bt_post(peer_name_dispatch, result)) {
        free(result);
        puts("USBPods: remote name event queue full\n");
    }
}

static void request_peer_name(void)
{
    if (!linked || !encrypted || disconnecting || name_resolved ||
        name_attempts >= NAME_ATTEMPTS_MAX ||
        (name_attempts && ticks - name_requested_at < NAME_RETRY_TICKS) ||
        !btstack_get_conn_device(peer)) return;
    /* Address is an explicit six-byte command argument. Keep the emitter
     * command flag even when the library has not selected a Source channel. */
    name_attempts++;
    name_requested_at = ticks;
    u32 result = bt_emitter_cmd_prepare(USER_CTRL_READ_REMOTE_NAME, 6, peer);
    if (result) {
        printf("USBPods: remote name request failed: 0x%x\n", result);
    }
}

static void a2dp_connected(void)
{
    if (channel_open || disconnecting) {
        return;
    }
    channel_open = linked = 1;
    channel_mask |= A2DP_SOURCE_MEDIA_CHANNELS;
    connecting = 0;
    retries = 0; /* An ACL alone is not a successful audio connection. */
    profile_due = 0;
    if (pair_selected) {
        struct usbpods_settings cfg;
        usbpods_settings_get(&cfg);
        struct usbpods_slot *old = &cfg.slots[pair_slot];
        if (usbpods_slot_valid(old) && memcmp(old->addr, peer, 6)) {
            delete_link_key(old->addr, 0);
        }
        usbpods_settings_remember(pair_slot, peer, peer_name);
        pair_selected = 0;
    }
    puts("USBPods: A2DP Source connected\n");
    /* OPEN's accepted configuration exists before host playback/START.
     * This getter is audited in the bundled library, never called before
     * successful bt_a2dp_source_init and Source media readiness. */
#if USBPODS_LHDC_SOURCE
    u32 lhdc_bitrate = usbpods_lhdc_source_bitrate(peer);
#endif
#if USBPODS_LDAC_SOURCE
    u32 ldac_format = usbpods_ldac_source_format(peer);
    if (ldac_format) {
        struct usbpods_settings ldac_cfg;
        usbpods_settings_get(&ldac_cfg);
        static const u32 ldac_bps[] = {990000, 660000, 330000};
        static const u32 ldac_44_bps[] = {909000, 606000, 303000};
        u32 bitrate = USBPODS_PCM_RATE(ldac_format) == 44100
                      ? ldac_44_bps[ldac_cfg.ldac_quality] : ldac_bps[ldac_cfg.ldac_quality];
        usbpods_codec_negotiated_ldac(ldac_format, bitrate);
    } else
#endif
#if USBPODS_LHDC_SOURCE
    if (lhdc_bitrate) {
        usbpods_codec_negotiated_lhdc(usbpods_lhdc_source_format(peer), lhdc_bitrate);
    } else
#endif
    {
        usbpods_codec_negotiated(a2dp_sbc_encoder_get_param(peer));
    }
    publish_snapshot();
    request_peer_name();
    usbpods_codec_log(peer_name);
    struct usbpods_audio_snapshot live;
    usbpods_codec_get(&live);
    logged_generation = live.generation;
    logged_media_open = 1;
#if USBPODS_LHDC_SOURCE
    /* A rate set during discovery can miss this session's SEP snapshot. */
    if (lhdc_bitrate) {
        struct usbpods_settings cfg;
        usbpods_settings_get(&cfg);
        if (reconnect_for_lhdc_rate(cfg.lhdc_rate)) {
            return;
        }
    }
#endif
    if (!reconnect_for_usb_format(&live)) {
        bt_emitter_send_media_toggle(peer, playback);
    }
}

static void profile_connect(void)
{
    if (!linked || !encrypted || channel_open || disconnecting || profile_timed_out) {
        return;
    }
    /* USBPods allows one Classic ACL. An AVDTP channel for it may already
     * be opening through SDK discovery or a previous request. */
    if (!btstack_get_conn_device(peer) || l2cap_search_channel_exist_via_psm(AVDTP_PSM)) {
        return;
    }
    source_role_enable();
    /* a2dp_send_cmd uses support_profile to choose the local endpoint.
     * Select Source by marking the remote peer as an Audio Sink. */
    u8 *support_profile = (u8 *)user_stack_configs + STACK_SUPPORT_PROFILE_OFFSET;
    u16 profiles;
    memcpy(&profiles, support_profile, sizeof(profiles));
    profiles |= REMOTE_AUDIO_SINK;
    memcpy(support_profile, &profiles, sizeof(profiles));
    profile_result = a2dp_send_cmd(peer, A2DP_CMD_CONNECT);
    profile_attempts++;
    profile_due = ticks + PROFILE_RETRY_TICKS;
    printf("USBPods: AVDTP connect on encrypted ACL: attempt=%u channels=0x%x result=%d\n",
           profile_attempts, channel_mask, profile_result);
}

static u8 a2dp_source_media_open(u32 channels)
{
    return (channels & A2DP_SOURCE_MEDIA_CHANNELS) == A2DP_SOURCE_MEDIA_CHANNELS;
}

static void profile_poll(void)
{
    if (!linked || disconnecting) {
        return;
    }
    channel_mask = bt_get_curr_channel_state_for_addr(peer);
    if (a2dp_source_media_open(channel_mask)) {
        a2dp_connected();
    }
    if (channel_open || profile_timed_out) {
        return;
    }
    if (ticks - profile_started >= PROFILE_TIMEOUT_TICKS) {
        profile_timed_out = 1;
        profile_due = 0;
        printf("USBPods: A2DP setup timeout: ACL=%u encrypted=%u emitter=%u "
               "channels=0x%x requests=%u result=%d; c=retry, d=disconnect\n",
               linked, encrypted, bt_get_emitter_enable_flag(), channel_mask,
               profile_attempts, profile_result);
    } else if (profile_due && ticks >= profile_due && profile_attempts < PROFILE_ATTEMPTS_MAX) {
        profile_connect();
    }
}

static void cancel_search(void)
{
    if (searching) {
        bt_emitter_cmd_prepare(USER_CTRL_INQUIRY_CANCEL, 0, NULL);
        searching = 0;
    }
}

static void after_disconnect(void)
{
    linked = connecting = disconnecting = channel_open = 0;
    encrypted = profile_attempts = profile_timed_out = 0;
    name_attempts = name_resolved = 0;
    channel_mask = 0;
    profile_due = 0;
    waiting_inquiry_cancel = 0;
    waiting_candidate_page = 0;
    pair_selected = 0;
    a2dp_sbc_encoder_init(NULL);
    usbpods_codec_clear();
    logged_media_open = 0;
    sbc_requested_format = 0;
#if USBPODS_LDAC_SOURCE
    ldac_requested_format = 0;
#endif
#if USBPODS_LHDC_SOURCE
    lhdc_requested_format = 0;
#endif
    u8 action = next_action;
    next_action = 0;
    if (action == 'r') {
        retry_enabled = 1;
        retries = 0;
        dial_peer();
        return;
    }
    usb_reconnect_format = 0;
    memset(peer, 0, sizeof(peer));
    memset(peer_name, 0, sizeof(peer_name));
    if (action == 'p') {
        start_pairing();
    } else if (action == 'c') {
        retry_enabled = 1;
        retries = 0;
        connect_slot();
    } else if (retry_enabled && retries < 3) {
        retries++;
        retry_at = ticks + 40; /* 2 seconds */
    }
}

static void disconnect_result_poll(void)
{
    spin_lock(&disconnect_lock);
    u8 done = disconnect_job.state == 2;
    int result = disconnect_job.result;
    u8 addr[6];
    memcpy(addr, disconnect_job.addr, sizeof(addr));
    if (done) {
        disconnect_job.state = 0;
    }
    spin_unlock(&disconnect_lock);
    if (done && result && disconnecting && !memcmp(addr, peer, sizeof(addr))) {
        control_result = result;
        disconnecting = 0;
        next_action = 0;
        printf("USBPods: disconnect command failed: %d\n", result);
    }
}

static void disconnect_worker(void *unused)
{
    u8 addr[6];
    spin_lock(&disconnect_lock);
    memcpy(addr, disconnect_job.addr, sizeof(addr));
    u8 cancel_page = disconnect_job.cancel_page;
    spin_unlock(&disconnect_lock);
    int result = bt_cmd_prepare_for_addr(addr, cancel_page ? USER_CTRL_CONNECTION_CANCEL
                                                         : USER_CTRL_DISCONNECTION_HCI,
                                        0, NULL);
    spin_lock(&disconnect_lock);
    disconnect_job.result = result;
    disconnect_job.state = 2;
    spin_unlock(&disconnect_lock);
}

static void disconnect_peer(u8 action)
{
    if (disconnecting) {
        next_action = action;
        return;
    }
    disconnect_result_poll();
    spin_lock(&disconnect_lock);
    u8 pending = disconnect_job.state != 0;
    spin_unlock(&disconnect_lock);
    if (pending) {
        control_result = USBPODS_BUSY;
        return;
    }
    retry_enabled = 0;
    retry_at = 0;
    next_action = action;
    pair_selected = 0;
    u8 was_searching = searching || waiting_candidate_page;
    waiting_candidate_page = 0;
    cancel_search();
    if (linked || connecting) {
        disconnecting = 1;
        page_started = ticks;
        /* Cancel an outstanding page or disconnect an established ACL, once.
         * The address is copied because the asynchronous job outlives this call. */
        spin_lock(&disconnect_lock);
        memcpy(disconnect_job.addr, peer, sizeof(peer));
        disconnect_job.cancel_page = !linked;
        disconnect_job.state = 1;
        spin_unlock(&disconnect_lock);
        int msg[] = {(int)disconnect_worker, 1, 0};
        control_result = os_taskq_post_type("app_core", Q_CALLBACK, ARRAY_SIZE(msg), msg);
        if (control_result) {
            spin_lock(&disconnect_lock);
            disconnect_job.state = 0;
            spin_unlock(&disconnect_lock);
            disconnecting = 0;
            next_action = 0;
            printf("USBPods: disconnect command queue failed: %d\n", control_result);
        }
    } else if (was_searching) {
        /* Inquiry cancellation is asynchronous. Starting another inquiry
         * before its completion can make the controller reject the new scan. */
        disconnecting = waiting_inquiry_cancel = 1;
        page_started = ticks;
    } else {
        after_disconnect();
    }
}

static void start_pairing(void)
{
    if (!ready || linked || connecting || searching || disconnecting || waiting_candidate_page) {
        return;
    }
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    pair_slot = cfg.slot;
    pair_selected = 0;
    scan_count = 0;
    memset(scan_results, 0, sizeof(scan_results));
    u8 length = 10; /* 12.8 seconds, same as the SDK emitter example. */
    source_role_enable();
    bt_cmd_prepare(USER_CTRL_WRITE_SCAN_DISABLE, 0, NULL);
    bt_cmd_prepare(USER_CTRL_WRITE_CONN_DISABLE, 0, NULL);
    searching = 1;
    control_result = bt_cmd_prepare(USER_CTRL_SEARCH_DEVICE, 1, &length);
    if (control_result) {
        searching = 0;
        puts("USBPods: inquiry command failed\n");
    } else {
        printf("USBPods: pairing into slot %u\n", pair_slot + 1);
    }
}

static u8 inquiry_result(char *name, u8 name_len, u8 *addr, u32 dev_class, char rssi)
{
    /* Accept audio/video peers, excluding phones, computers and HID devices.
     * Once a candidate is chosen, queued inquiry results cannot replace it. */
    if (!searching || linked || connecting || disconnecting ||
        waiting_candidate_page || (dev_class & 0x1f00) != 0x0400) {
        return 0;
    }
    unsigned int index;
    for (index = 0; index < scan_count; index++) {
        if (!memcmp(scan_results[index].addr, addr, 6)) break;
    }
    if (index < USBPODS_SCAN_COUNT) {
        if (index == scan_count) scan_count++;
        struct usbpods_scan_entry *entry = &scan_results[index];
        memcpy(entry->addr, addr, 6);
        entry->rssi = rssi;
        memset(entry->name, 0, sizeof(entry->name));
        if (name) memcpy(entry->name, name, MIN(name_len, sizeof(entry->name) - 1));
    }
    publish_snapshot();
    if (scan_only) {
        return 0; /* Web scans collect candidates; the host selects one. */
    }
    unsigned int len = MIN(name_len, sizeof(peer_name) - 1);
    memset(peer_name, 0, sizeof(peer_name));
    if (name && len) {
        memcpy(peer_name, name, len);
    } else {
        strcpy(peer_name, "Bluetooth headphones");
    }
    memcpy(peer, addr, sizeof(peer));
    source_role_enable();
    u32 result = bt_emitter_cmd_prepare(USER_CTRL_INQUIRY_CANCEL, 0, NULL);
    if (result) {
        printf("USBPods: candidate inquiry cancel failed: 0x%x\n", result);
        return 0;
    }
    searching = 0;
    waiting_candidate_page = pair_selected = 1;
    printf("USBPods: found %s (RSSI %d), waiting for inquiry cancel\n", peer_name, rssi);
    publish_snapshot();
    /* Do not let hci_vendor.c.o use bt_cmd_prepare(START_CONNEC_VIA_ADDR):
     * its receiver command flag selects Audio Source instead of Audio Sink.
     * Page through the emitter API after INQUIRY_COMPLETE instead. */
    return 0;
}

static void dial_peer(void)
{
    source_role_enable();
    connecting = 1;
    page_started = ticks;
    u32 result = bt_emitter_cmd_prepare(USER_CTRL_START_CONNEC_VIA_ADDR, 6, peer);
    control_result = result;
    printf("USBPods: emitter page %s: result=0x%x\n", peer_name, result);
    if (result) {
        connecting = 0;
        puts("USBPods: connect command failed\n");
    }
}

static void connect_slot(void)
{
    if (!ready || linked || connecting || searching || disconnecting || waiting_candidate_page) {
        return;
    }
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    struct usbpods_slot *slot = &cfg.slots[cfg.slot];
    if (!usbpods_slot_valid(slot)) {
        scan_only = 0;
        start_pairing();
        return;
    }
    memcpy(peer, slot->addr, sizeof(peer));
    memcpy(peer_name, slot->name, sizeof(peer_name));
    dial_peer();
}

static void playback_dispatch(void *arg)
{
    playback = (u32)arg != 0;
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    if (playback && cfg.connmode == 3 && !linked && !connecting && !searching &&
        !disconnecting && !waiting_candidate_page) {
        connect_slot();
    }
    if (channel_open && !disconnecting) {
        struct usbpods_audio_snapshot live;
        usbpods_codec_get(&live);
        if (!reconnect_for_usb_format(&live)) {
            bt_emitter_send_media_toggle(peer, playback);
        }
    }
    publish_snapshot();
}

void usbpods_bt_playback(u8 enabled)
{
    if (bt_post(playback_dispatch, (void *)(u32)enabled)) {
        puts("USBPods: playback command queue full\n");
    }
}

static void command_dispatch(void *arg)
{
    u8 command = (u32)arg;
    struct usbpods_settings cfg;
    if (command == 't') {
        if (!ready || disconnecting) return;
        command = (linked || connecting || searching || waiting_candidate_page) ? 'd' : 'c';
    }
    switch (command) {
    case 'p':
        scan_only = 0;
        disconnect_peer('p');
        break;
    case 'c':
        retry_enabled = 1;
        retries = 0;
        if (linked && !channel_open) {
            profile_wait_begin();
            profile_connect();
        } else {
            connect_slot();
        }
        break;
    case 'd':
        disconnect_peer(0);
        break;
    case '1':
    case '2':
        usbpods_settings_select(command - '1');
        disconnect_peer('c');
        break;
    case 'r':
        usbpods_settings_get(&cfg);
        for (int i = 0; i < USBPODS_SLOT_COUNT; i++) {
            if (usbpods_slot_valid(&cfg.slots[i])) {
                delete_link_key(cfg.slots[i].addr, 0);
            }
        }
        usbpods_settings_clear();
        if (apply_rf_switch(0) != USBPODS_OK) {
            puts("USBPods: failed to restore external antenna\n");
        }
        apply_tx_power(USBPODS_TX_POWER_AUTO);
        disconnect_peer(0);
        puts("USBPods: forgotten both slots and their link keys\n");
        break;
    default:
        break;
    }
    publish_snapshot();
}

/* Called ONLY by the bounded USB command drain on btstack. */
int usbpods_bt_control(u8 command, u8 value, u8 extra)
{
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
#if USBPODS_LDAC_SOURCE
    if (command == USBPODS_CMD_LDAC_MODE || command == USBPODS_CMD_LDAC_QUALITY) {
        int result = usbpods_settings_option(command, value, extra);
        u8 previous = command == USBPODS_CMD_LDAC_MODE ? USBPODS_LDAC_MODE(cfg) : cfg.ldac_quality;
        if (result == USBPODS_OK && previous != value && channel_open &&
            !disconnecting && usbpods_ldac_source_format(peer)) {
            puts("USBPods: LDAC settings changed; reconnecting peer\n");
            /* Stop consuming USB PCM before the SDK's HCI teardown waits.
             * Otherwise old-session PCM fills the ring while sends pause. */
            a2dp_sbc_encoder_init(NULL);
            disconnect_peer('r');
            publish_snapshot();
        }
        return result;
    }
#endif
#if USBPODS_LHDC_SOURCE
    if (command == USBPODS_CMD_LHDC_MODE) {
        int result = usbpods_settings_option(command, value, extra);
        if (result == USBPODS_OK && USBPODS_LHDC_MODE(cfg) != value &&
            channel_open && !disconnecting && usbpods_lhdc_source_format(peer)) {
            puts("USBPods: LHDC FFT mode changed; reconnecting peer\n");
            a2dp_sbc_encoder_init(NULL);
            disconnect_peer('r');
            publish_snapshot();
        }
        return result;
    }
    if (command == USBPODS_CMD_LHDC_RATE) {
        int result = usbpods_settings_option(command, value, extra);
        if (result == USBPODS_OK && cfg.lhdc_rate != value) {
            reconnect_for_lhdc_rate(value);
            publish_snapshot();
        }
        return result; /* Acknowledges the setting, not asynchronous reconnection. */
    }
#endif
    if (!ready) return USBPODS_NOT_READY;
    control_result = 0;
    switch (command) {
    case USBPODS_CMD_RF_SWITCH:
        if (value > 1) return USBPODS_INVALID;
        if (apply_rf_switch(value) != USBPODS_OK) {
            apply_rf_switch(USBPODS_RF_SWITCH(cfg));
            publish_snapshot();
            return USBPODS_FAILED;
        }
        publish_snapshot();
        return usbpods_settings_option(command, value, extra);
    case USBPODS_CMD_TX_POWER: {
        /* An outgoing page may already have allocated its controller link. */
        if (connecting && !disconnecting) return USBPODS_BUSY;
        int result = usbpods_settings_option(command, value, extra);
        if (result == USBPODS_OK && (linked || usbpods_tx_power(&cfg) != value)) {
            apply_tx_power(value);
        }
        return result;
    }
    case 1: /* CONNECT: repeated clicks do not restart an active page. */
        if (disconnecting || searching) return USBPODS_BUSY;
        if (channel_open || connecting || waiting_candidate_page) return USBPODS_OK;
        command_dispatch((void *)(u32)'c');
        break;
    case 2:
        if (!disconnecting) disconnect_peer(0);
        else if (next_action == 'r') next_action = 0; /* Cancel automatic reconnect. */
        break;
    case 3: /* Select slot and connect. DEFAULT only changes selection. */
    case 11:
        if (value < 1 || value > 2) return USBPODS_INVALID;
        if (disconnecting) return USBPODS_BUSY;
        if (cfg.slot == value - 1 && (connecting || channel_open)) return USBPODS_OK;
        usbpods_settings_select(value - 1);
        disconnect_peer('c');
        break;
    case 12:
        if (value < 1 || value > 2) return USBPODS_INVALID;
        usbpods_settings_select(value - 1);
        break;
    case 13:
        if (linked || connecting || searching || disconnecting || waiting_candidate_page) return USBPODS_BUSY;
        usbpods_settings_swap();
        break;
    case 14:
        if (value < 1 || value > 2) return USBPODS_INVALID;
        if (usbpods_slot_valid(&cfg.slots[value - 1])) {
            delete_link_key(cfg.slots[value - 1].addr, 0);
            if ((linked || connecting) && !memcmp(peer, cfg.slots[value - 1].addr, 6)) {
                disconnect_peer(0);
            }
            usbpods_settings_clear_slot(value - 1);
        }
        break;
    case 16:
        if (searching && scan_only) return USBPODS_OK;
        if (linked || connecting || searching || disconnecting || waiting_candidate_page)
            return USBPODS_BUSY;
        scan_only = 1;
        start_pairing();
        break;
    case 10:
        if (searching || connecting || waiting_candidate_page || disconnecting) return USBPODS_BUSY;
        scan_only = 0;
        if (value == 1 || value == 2) usbpods_settings_select(value - 1);
        disconnect_peer('p');
        break;
    case 15: {
        if (value >= scan_count) return USBPODS_INVALID;
        /* A retry after successful selection must not replace the peer. */
        if (connecting || waiting_candidate_page || channel_open) {
            return !memcmp(peer, scan_results[value].addr, 6) ? USBPODS_OK : USBPODS_BUSY;
        }
        if (linked || disconnecting) return USBPODS_BUSY;
        struct usbpods_scan_entry entry = scan_results[value];
        memcpy(peer, entry.addr, 6);
        snprintf(peer_name, sizeof(peer_name), "%s", entry.name);
        pair_slot = cfg.slot;
        pair_selected = 1;
        if (searching) {
            control_result = bt_emitter_cmd_prepare(USER_CTRL_INQUIRY_CANCEL, 0, NULL);
            if (control_result) {
                pair_selected = 0;
                return USBPODS_FAILED;
            }
            searching = 0;
            waiting_candidate_page = 1;
        } else {
            dial_peer();
        }
        break;
    }
    case 28: /* Lite port's saved list has the same two-slot ownership. */
    case 29:
    case 30: {
        u8 slots[2], count = 0;
        for (int i = 0; i < 2; i++) {
            if (usbpods_slot_valid(&cfg.slots[i])) slots[count++] = i;
        }
        if (value >= count) return command == 29 ? USBPODS_OK : USBPODS_INVALID;
        u8 source = slots[value];
        if (command == 29) return usbpods_bt_control(14, source + 1, 0);
        if (command == 30) return usbpods_bt_control(3, source + 1, 0);
        if (extra < 1 || extra > 2) return USBPODS_INVALID;
        if (linked || connecting || searching || disconnecting || waiting_candidate_page) return USBPODS_BUSY;
        if (source != extra - 1) usbpods_settings_swap();
        usbpods_settings_select(extra - 1);
        break;
    }
    case 4: command_dispatch((void *)(u32)'r'); break;
    default: return USBPODS_UNSUPPORTED;
    }
    publish_snapshot();
    return control_result ? USBPODS_FAILED : USBPODS_OK;
}

void usbpods_bt_command(u8 command)
{
    /* The SDK HID report is a 16-bit consumer-control bitmap. */
    u16 key = 0;
    switch (command) {
    case '/': key = BIT(3); break;
    case ',': key = BIT(4); break;
    case '.': key = BIT(5); break;
    case '[': key = BIT(0); break;
    case ']': key = BIT(1); break;
    default: break;
    }
    if (key) {
        usbpods_usb_key(key);
    } else if (bt_post(command_dispatch, (void *)(u32)command)) {
        puts("USBPods: Bluetooth command queue full\n");
    }
}

/* Native AVRCP target hooks, as used by wifi_soundbox/mode/bt/bt_emitter.c. */
void emitter_rx_avctp_opid_deal(u8 command, u8 id)
{
    u8 key = 0;
    switch (command) {
    case 0x41: key = '['; break;
    case 0x42: key = ']'; break;
    case 0x44:
    case 0x46: key = '/'; break;
    case 0x4b: key = ','; break;
    case 0x4c: key = '.'; break;
    default: break;
    }
    if (key) {
        usbpods_console_input(key);
    }
}

static void event_dispatch(void *arg)
{
    struct queued_bt_event *queued = arg;
    struct bt_event *event = &queued->event;
    printf("USBPods BT event: from=%u event=0x%x value=0x%x\n",
           queued->from, event->event, event->value);
    if (queued->from == BT_EVENT_FROM_CON) {
        switch (event->event) {
        case BT_STATUS_INIT_OK: {
            ready = 1;
            int result = bt_a2dp_source_init(NULL, 0, 1);
            printf("USBPods: A2DP Source init result=%d\n", result);
            if (result < 0) {
                ready = 0;
                control_result = result;
                break;
            }
            source_role_enable();
            bt_set_disable_hfp_ag_flag(1);
            if (bt_hfp_ag_buf_init(NULL, 0, 1)) {
                puts("USBPods: HFP AG battery initialization failed\n");
            }
            bt_set_emitter_pin_code_flag(0);
            bt_inquiry_result_handle_register(inquiry_result);
            bt_read_remote_name_handle_register(peer_name_result);
            struct usbpods_settings cfg;
            usbpods_settings_get(&cfg);
            /* Controller initialization clears the fixed BR/EDR level. */
            if (usbpods_tx_power(&cfg) != USBPODS_TX_POWER_AUTO) {
                bredr_set_fix_pwr(usbpods_tx_power(&cfg));
            }
            retry_enabled = cfg.boot_connect;
            if (cfg.boot_connect && cfg.connmode != 3) {
                connect_slot();
            }
            break;
        }
        case BT_STATUS_FIRST_CONNECTED:
            acl_connected(event->args);
            break;
        case BT_STATUS_ENCRY_COMPLETE:
            acl_connected(NULL);
            encrypted = 1;
            request_peer_name();
            if (!channel_open && !profile_attempts) {
                profile_due = ticks + 20; /* Allow 1 second for native profile setup. */
            }
            break;
        case BT_STATUS_CONN_A2DP_CH:
            if (a2dp_source_media_open(event->value)) {
                a2dp_connected();
            }
            break;
        case BT_STATUS_DISCON_A2DP_CH:
            channel_open = 0;
            a2dp_sbc_encoder_init(NULL);
            usbpods_codec_clear();
            logged_media_open = 0;
            if (linked && !disconnecting) {
                profile_wait_begin();
            }
            break;
        case BT_STATUS_FIRST_DISCONNECT:
            /* HCI_DISCONNECTION_COMPLETE owns the next scan/page transition.
             * Processing it twice can cancel a new slot connection. */
            channel_open = 0;
            a2dp_sbc_encoder_init(NULL);
            usbpods_codec_clear();
            logged_media_open = 0;
            break;
        default:
            break;
        }
    } else if (queued->from == BT_EVENT_FROM_HCI) {
        switch (event->event) {
        case HCI_EVENT_USER_CONFIRMATION_REQUEST: {
            u8 accept = 1;
            bt_emitter_cmd_prepare(USER_CTRL_PAIR, 1, &accept);
            break;
        }
        case HCI_EVENT_INQUIRY_COMPLETE:
            searching = 0;
            puts("USBPods: inquiry finished\n");
            if (waiting_inquiry_cancel) {
                after_disconnect();
            } else if (waiting_candidate_page) {
                waiting_candidate_page = 0;
                dial_peer();
            }
            break;
        case HCI_EVENT_CONNECTION_COMPLETE:
            if (event->value) {
                after_disconnect();
            } else {
                acl_connected(NULL);
            }
            break;
        case HCI_EVENT_DISCONNECTION_COMPLETE:
            if (linked || connecting || disconnecting) {
                after_disconnect();
            }
            break;
        default:
            break;
        }
    }
    publish_snapshot();
    free(queued);
}

void usbpods_bt_event(struct sys_event *event)
{
    if (event->from != BT_EVENT_FROM_CON && event->from != BT_EVENT_FROM_HCI) {
        return;
    }
    struct queued_bt_event *queued = malloc(sizeof(*queued));
    if (!queued) {
        puts("USBPods: Bluetooth event allocation failed\n");
        return;
    }
    queued->from = event->from;
    memcpy(&queued->event, event->payload, sizeof(queued->event));
    if (bt_post(event_dispatch, queued)) {
        free(queued);
        puts("USBPods: Bluetooth event queue full\n");
    }
}

static void tick_dispatch(void *unused)
{
    ticks++;
    disconnect_result_poll();
    usbpods_control_tick();
    if (connecting && ticks - page_started > 240 && !disconnecting) {
        disconnect_peer(0);
    }
    if (disconnecting && ticks - page_started > 240) {
        /* Do not begin another page until the controller confirms disconnect. */
        puts("USBPods: disconnect timeout; waiting for controller\n");
        page_started = ticks;
    }
    if (retry_at && ticks >= retry_at && !linked && !connecting && !disconnecting) {
        retry_at = 0;
        connect_slot();
    }
    profile_poll();
    request_peer_name();
    struct usbpods_audio_snapshot live;
    usbpods_codec_get(&live);
    if (channel_open && live.codec && (!logged_media_open || logged_generation != live.generation)) {
        usbpods_codec_log(peer_name);
        logged_generation = live.generation;
        logged_media_open = 1;
    }
    u8 on = 1;
    if (searching) {
        on = (ticks & 1);
    } else if (connecting || waiting_candidate_page || (linked && !channel_open)) {
        struct usbpods_settings cfg;
        usbpods_settings_get(&cfg);
        u8 phase = ticks % 24;
        on = phase < 2 || (cfg.slot && phase >= 4 && phase < 6);
    }
    usbpods_led_set(on);
    publish_snapshot();
}

static void bt_tick(void *unused)
{
    /* Keep configuration responsive even when radio INIT reports failure. */
    bt_post(tick_dispatch, NULL);
}

static void pump_dispatch(void *unused)
{
    /* Media-ready callbacks may already be queued when teardown starts. */
    if (!disconnecting) {
        usbpods_audio_pump(NULL);
    }
    /* Keep one coalesced callback across the active pump. The periodic timer
     * is a backstop if a media-ready notification arrived while it ran. */
    spin_lock(&pump_lock);
    pump_queued = 0;
    spin_unlock(&pump_lock);
}

static void request_pump(void)
{
    spin_lock(&pump_lock);
    u8 post = !pump_queued;
    pump_queued = 1;
    spin_unlock(&pump_lock);
    if (post && bt_post(pump_dispatch, NULL)) {
        /* Leave the queued payload intact. The 5 ms timer will retry. */
        spin_lock(&pump_lock);
        pump_queued = 0;
        spin_unlock(&pump_lock);
    }
}

#if USBPODS_LHDC_SOURCE || USBPODS_LDAC_SOURCE
void usbpods_bt_media_ready(void)
{
    /* A running LHDC encoder already has a native A2DP START. */
    if (ready) {
        request_pump();
    }
}
#endif

static void pump_tick(void *unused)
{
    if (ready) {
        request_pump();
    }
}

void usbpods_bt_status(void)
{
    printf("BT: ready=%u ACL=%u encrypted=%u scanning=%u wait-page=%u connecting=%u A2DP=%u "
           "channels=0x%x profile-requests=%u last-result=%d timeout=%u\n",
           ready, linked, encrypted, searching, waiting_candidate_page, connecting, channel_open,
           channel_mask, profile_attempts, profile_result, profile_timed_out);
}

int usbpods_bt_init(void)
{
    struct usbpods_settings cfg;
    usbpods_settings_get(&cfg);
    gpio_set_pull_up(TCFG_RF_SWITCH_IO, 0);
    gpio_set_pull_down(TCFG_RF_SWITCH_IO, 0);
    gpio_set_die(TCFG_RF_SWITCH_IO, 1);
    if (apply_rf_switch(USBPODS_RF_SWITCH(cfg)) != USBPODS_OK) {
        puts("USBPods: antenna switch initialization failed\n");
    }
    bt_max_pwr_set(USBPODS_TX_POWER_MAX, 6, 6, 10);
    bt_set_user_ctrl_conn_num(1);
    set_bt_data_rate_acl_3mbs_mode(1);
    bt_set_page_timeout_value(8000);
    bt_set_super_timeout_value(8000);
    bt_set_simple_pair_param(3, 0, 2);
    lmp_set_sniff_disable();
    bt_change_hci_class_type(0x08043c); /* Audio/video source, audio service. */
    int err = btstack_init();
    if (err) {
        printf("USBPods: btstack init failed: %d\n", err);
        return err;
    }
    if (!sys_timer_add(NULL, bt_tick, 50) || !sys_timer_add(NULL, pump_tick, 5)) {
        puts("USBPods: Bluetooth timer creation failed\n");
        return -1;
    }
    return 0;
}
