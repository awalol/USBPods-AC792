"""Exercise actual LDAC Source selection, strict capabilities and SBC fallback."""

from pathlib import Path
import re
import shutil
import subprocess
import tempfile


app = Path(__file__).resolve().parents[1]
cc = shutil.which("gcc") or shutil.which("clang")
if not cc:
    raise SystemExit("A host C compiler is required")

header = re.sub(r"^#include.*$", "", (app / "include/usbpods.h").read_text(), flags=re.M)
source = re.sub(r'^#include "(app_config.h|system/includes.h|usbpods.h)"\n',
                "", (app / "audio/ldac_source.c").read_text(), flags=re.M)
preamble = r"""
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int16_t s16;
typedef int32_t s32;
struct sys_event;
#define BIT(n) (1u << (n))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define USBPODS_LDAC_SOURCE 1
"""
tests = r"""
struct _avdtp_sep_ind { int placeholder; };
const struct _avdtp_sep_ind usbpods_ldac_sep = {0};
static struct a2dp_conn conn;
static struct usbpods_settings cfg;
static u32 requested_format = USBPODS_PCM_DEFAULT;
static unsigned int discoveries, registrations;
void usbpods_settings_get(struct usbpods_settings *out) { *out = cfg; }
u32 usbpods_codec_requested_format(u8 codec) {
    assert(codec == USBPODS_CODEC_LDAC);
    return requested_format;
}
struct a2dp_conn *__a2dp_conn_for_addr(const u8 *addr) { return &conn; }
void avdtp_discover_req(struct avdtp *session) { assert(session == &conn.session); discoveries++; }
void avdtp_sep_init(struct avdtp *session, int role,
                   const struct _avdtp_sep_ind *callbacks, u8 codec)
{
    assert(!role && codec == 11 && callbacks == &usbpods_ldac_sep);
    struct _avdtp_local_sep *sep = &session->local_seps[2];
    sep->callbacks = callbacks;
    sep->session = session;
    sep->codec = codec;
    registrations++;
}
static void reset(void)
{
    memset(&conn, 0, sizeof(conn));
    conn.session.core.discovery = 0x0134;
    usbpods_ldac_register(&conn.session, &usbpods_ldac_sep);
}
int main(void)
{
    u8 caps[64], caplen, error[2], output[64], len;
    struct avdtp *session = &conn.session;
    struct _avdtp_local_sep *sep = &session->local_seps[2];
    usbpods_ldac_getcap(0, caps, &caplen, 0);
    const u8 expected[] = {1,0,7,10,0,0xff,0x2d,1,0,0,0xaa,0,0x34,1};
    assert(caplen == sizeof(expected) && !memcmp(caps, expected, caplen));
    cfg.preferred_codec = USBPODS_CODEC_SBC;
    reset(); assert(!registrations);
    cfg.preferred_codec = USBPODS_CODEC_AUTO;
    cfg.codec_dis = BIT(USBPODS_CODEC_LDAC);
    reset(); assert(!registrations);
    cfg.codec_dis = 0;
    reset(); assert(registrations == 1);
    assert(!usbpods_ldac_source_format(NULL) && !usbpods_ldac_source_channels(NULL));
    cfg.preferred_codec = USBPODS_CODEC_LDAC;
    const u32 rates[] = {44100,48000,96000};
    const u8 fields[] = {0x20,0x10,0x04};
    for (unsigned int i = 0; i < ARRAY_SIZE(rates); i++) {
        for (u8 bits = 16; bits <= 24; bits += 8) {
            requested_format = USBPODS_PCM_FORMAT(rates[i], bits);
            reset();
            usbpods_ldac_select(session, caps, caplen);
            assert(session->core.selected == sep && sep->config[10] == fields[i]);
            assert(sep->config[14] == bits && session->core.remote_index == 3);
            assert((session->core.discovery & 0x0f00) == 0x0600);
            assert(!usbpods_ldac_setconf(sep, caps, caplen, &len, error));
            caps[12] = fields[i];
            assert(usbpods_ldac_setconf(sep, caps, caplen, NULL, error));
            sep->seid_flags |= 2;
            assert(usbpods_ldac_source_format(NULL) == requested_format);
            assert(usbpods_ldac_source_channels(NULL) == 2);
            assert(usbpods_ldac_source_channel_mode(NULL) == 1);
            memset(output, 0, sizeof(output)); output[0] = 1;
            usbpods_ldac_getconf(sep, output, &len);
            assert(len == caplen && !memcmp(output + 2, caps + 2, caplen - 2));
            u8 kind = 0;
            usbpods_ldac_media_open(session, &kind);
            assert(kind == 11);
            session->core.discovery |= 0x1000;
            assert(!usbpods_ldac_source_format(NULL));
            usbpods_ldac_media_open(session, &kind);
            assert(kind == 11);
            usbpods_ldac_getcap(0, caps, &caplen, 0);
        }
    }
    requested_format = USBPODS_PCM_FORMAT(96000, 24);
    reset();
    caps[12] = 0x10;
    usbpods_ldac_select(session, caps, caplen);
    assert(sep->config[10] == 0x10 && (session->core.discovery & 0xf00) == 0x400);
    session->core.discovery += 0x10;
    caps[12] = 0x34;
    usbpods_ldac_select(session, caps, caplen);
    assert(sep->config[10] == 0x04 && session->core.remote_index == 4);
    /* Higher priority/tied existing vendor is never displaced. */
    struct _avdtp_local_sep *other = &session->local_seps[1];
    session->core.selected = other;
    session->core.discovery = 0x0634;
    usbpods_ldac_select(session, caps, caplen);
    assert(session->core.selected == other);

    reset();
    /* Malformed/truncated capabilities and unsupported wire formats. */
    for (u8 n = 0; n < caplen; n++) {
        usbpods_ldac_select(session, caps, n);
        assert(!session->core.selected);
        assert(!usbpods_ldac_setconf(sep, caps, n, NULL, error));
    }
    const u8 bad_rates[] = {0,0x08,0x02,0x01,0x30,0x34,0x14,0x24,0x80};
    for (unsigned int i = 0; i < ARRAY_SIZE(bad_rates); i++) {
        caps[12] = bad_rates[i];
        assert(!usbpods_ldac_setconf(sep, caps, caplen, NULL, error));
        assert(error[0] == 0xff && error[1] == 0x29);
    }
    caps[12] = 0x10;
    for (u8 mode = 0; mode < 8; mode++) {
        if (mode == 1) continue;
        caps[13] = mode;
        assert(!usbpods_ldac_setconf(sep, caps, caplen, NULL, error));
        if (!(mode & 1)) {
            usbpods_ldac_select(session, caps, caplen);
            assert(!session->core.selected);
        }
    }
    usbpods_ldac_getcap(0, caps, &caplen, 0);
    caps[12] = 0x10;
    memcpy(caps + caplen, caps, caplen);
    assert(!usbpods_ldac_setconf(sep, caps, 2 * caplen, NULL, error));
    assert(!usbpods_ldac_setconf(sep, caps + 2, caplen - 2, NULL, error));
    caps[caplen] = 4; caps[caplen + 1] = 0; /* Content Protection unsupported. */
    assert(!usbpods_ldac_setconf(sep, caps, caplen + 2, NULL, error));
    caps[caplen] = 8; /* Valid optional delay reporting. */
    assert(usbpods_ldac_setconf(sep, caps, caplen + 2, NULL, error));
    caps[caplen + 1] = 1;
    assert(!usbpods_ldac_setconf(sep, caps, caplen + 3, NULL, error));
    caps[6] ^= 1; /* Different vendor must not be mistaken for Sony LDAC. */
    assert(!usbpods_ldac_setconf(sep, caps, caplen, NULL, error));
    usbpods_ldac_getcap(0, caps, &caplen, 0);

    reset();
    usbpods_ldac_select(session, caps, caplen);
    session->core.command = AVDTP_SET_CONFIGURATION;
    usbpods_ldac_retry_sbc(session, 9);
    assert(!discoveries && session->core.selected == sep);
    usbpods_ldac_retry_sbc(session, AVDTP_SET_CONFIGURATION);
    assert(discoveries == 1 && !session->core.selected && (sep->config[15] & 0x80));
    usbpods_ldac_select(session, caps, caplen);
    assert(!session->core.selected);
    /* Rejection is local to this AVDTP connection. A new link can use LDAC. */
    reset();
    usbpods_ldac_select(session, caps, caplen);
    assert(session->core.selected == sep);
    sep->seid_flags |= 2;
    usbpods_ldac_retry_sbc(session, AVDTP_SET_CONFIGURATION);
    assert(discoveries == 1);
    puts("PASS: LDAC Source registration, 44.1/48/96 kHz, PCM depth, stereo, priorities, strict wire validation and SBC fallback");
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="usbpods-ldac-source-") as tmp:
    tmp = Path(tmp)
    probe = tmp / "probe.c"
    probe.write_text("\n".join((preamble, header, source, tests)), encoding="utf-8")
    exe = tmp / "probe.exe"
    subprocess.run([cc, "-std=c11", "-O2", probe, "-o", exe], check=True)
    subprocess.run([exe], check=True)
