#include "app_config.h"
#include "system/includes.h"
#include "btstack/avctp_user.h"
#include "btstack/btstack_task.h"
#include "classic/hci_lmp.h"
#include "event/bt_event.h"
#include "hci_event.h"
#include "gpio.h"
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
static volatile u8 pump_queued;
extern int a2dp_sbc_encoder_init(void *param);

/* Internal exports from the bundled WL83 btstack.a. The public command API
 * cannot select both an ACL by address and the emitter role before AVDTP opens. */
struct _stack_config;
extern struct _stack_config *user_stack_configs;
extern u8 bt_get_emitter_enable_flag(void);
extern int a2dp_send_cmd(u8 *addr, int command);
extern u8 l2cap_search_channel_exist_via_psm(u16 psm);

#define A2DP_CMD_CONNECT 50
#define AVDTP_PSM 0x0019
/* _stack_config.support_profile is a u16 at offset 10 in this SDK. */
#define STACK_SUPPORT_PROFILE_OFFSET 10
#define REMOTE_AUDIO_SINK BIT(5)
#define A2DP_SOURCE_MEDIA_CHANNELS (A2DP_SRC_CH | A2DP_CH)

#define PROFILE_RETRY_TICKS 60  /* 3 seconds; bt_tick runs every 50 ms. */
#define PROFILE_TIMEOUT_TICKS 400
#define PROFILE_ATTEMPTS_MAX 3

struct queued_bt_event {
    u8 from;
    struct bt_event event;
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

static void a2dp_connected(void)
{
    if (channel_open || disconnecting) {
        return;
    }
    channel_open = linked = 1;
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
    bt_emitter_send_media_toggle(peer, playback);
    puts("USBPods: A2DP Source connected\n");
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
    channel_mask = 0;
    profile_due = 0;
    waiting_inquiry_cancel = 0;
    waiting_candidate_page = 0;
    pair_selected = 0;
    a2dp_sbc_encoder_init(NULL);
    u8 action = next_action;
    next_action = 0;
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

static void disconnect_peer(u8 action)
{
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
        /* A connected Source is excluded from the SDK's receiver-default
         * selection. Address both commands to the peer explicitly. */
        bt_cmd_prepare_for_addr(peer, USER_CTRL_CONNECTION_CANCEL, 0, NULL);
        bt_cmd_prepare_for_addr(peer, USER_CTRL_DISCONNECTION_HCI, 0, NULL);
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
    u8 length = 10; /* 12.8 seconds, same as the SDK emitter example. */
    source_role_enable();
    bt_cmd_prepare(USER_CTRL_WRITE_SCAN_DISABLE, 0, NULL);
    bt_cmd_prepare(USER_CTRL_WRITE_CONN_DISABLE, 0, NULL);
    searching = 1;
    if (bt_cmd_prepare(USER_CTRL_SEARCH_DEVICE, 1, &length)) {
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
    if (channel_open) {
        bt_emitter_send_media_toggle(peer, playback);
    }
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
    switch (command) {
    case 'p':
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
        disconnect_peer(0);
        puts("USBPods: forgotten both slots and their link keys\n");
        break;
    default:
        break;
    }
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
            source_role_enable();
            bt_set_emitter_pin_code_flag(0);
            bt_inquiry_result_handle_register(inquiry_result);
            struct usbpods_settings cfg;
            usbpods_settings_get(&cfg);
            retry_enabled = cfg.boot_connect;
            if (cfg.boot_connect) {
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
            if (linked && !disconnecting) {
                profile_wait_begin();
            }
            break;
        case BT_STATUS_FIRST_DISCONNECT:
            /* HCI_DISCONNECTION_COMPLETE owns the next scan/page transition.
             * Processing it twice can cancel a new slot connection. */
            channel_open = 0;
            a2dp_sbc_encoder_init(NULL);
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
    u8 on = 1;
    if (searching) {
        on = (ticks & 1);
    } else if (connecting || waiting_candidate_page || (linked && !channel_open)) {
        struct usbpods_settings cfg;
        usbpods_settings_get(&cfg);
        u8 phase = ticks % 24;
        on = phase < 2 || (cfg.slot && phase >= 4 && phase < 6);
    } else if (usbpods_audio_streaming()) {
        on = (ticks % 20) < 10;
    }
    usbpods_led_set(on);
}

static void bt_tick(void *unused)
{
    if (ready) {
        bt_post(tick_dispatch, NULL);
    }
}

static void pump_dispatch(void *unused)
{
    usbpods_audio_pump(NULL);
    pump_queued = 0;
}

static void pump_tick(void *unused)
{
    if (ready && !pump_queued) {
        pump_queued = 1;
        if (bt_post(pump_dispatch, NULL)) {
            pump_queued = 0;
        }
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
    gpio_set_pull_up(TCFG_RF_SWITCH_IO, 0);
    gpio_set_pull_down(TCFG_RF_SWITCH_IO, 0);
    gpio_set_die(TCFG_RF_SWITCH_IO, 1);
    gpio_direction_output(TCFG_RF_SWITCH_IO, TCFG_RF_SWITCH_EXTERNAL);
    bt_max_pwr_set(10, 10, 10, 10);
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
