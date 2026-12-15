"""Add USBPods' Source format selection and optional LHDC V5/LDAC to WL83 A2DP."""

import hashlib
from pathlib import Path
import re
import subprocess
import sys
import tempfile


SDK_HASH = "25a9e36f12d9bf624649d12a74e59104e3eddf943692a950fc943c33b3343e44"


def replace_once(text, before, after):
    if text.count(before) != 1:
        raise ValueError(f"Unexpected SDK IR around {before!r}")
    return text.replace(before, after, 1)


def edit_function(ir, name, transform):
    start = re.search(rf"^define .*@{name}\(", ir, re.M)
    if start is None:
        raise ValueError(f"SDK IR is missing {name}")
    end = ir.index("\n}", start.start())
    return ir[:start.start()] + transform(ir[start.start():end]) + ir[end:]


def vendor_codecs(lhdc, ldac):
    return [("lhdc", 12)] * bool(lhdc) + [("ldac", 11)] * bool(ldac)


def a2dp(ir, lhdc, ldac=False):
    # This block runs only while selecting a configuration from remote
    # capabilities. Keep the SDK's wire/configuration and encoder setup in sync.
    def select_sbc_rate(code):
        selection = re.search(
            r"^  %106 = and i16 %105, 16, (!dbg !\d+)\n"
            r"(?:  %(?:107|108|109|110|111) = [^\n]+\n){5}"
            r"  %112 = or i16 %110, %108$", code, re.M,
        )
        if selection is None:
            raise ValueError("Missing native SBC Source sampling frequency selection")
        return replace_once(
            code, selection[0],
            "  %106 = zext i16 %105 to i32\n"
            f"  %107 = call i32 @usbpods_sbc_sample_rate(i32 %106), {selection[1]}\n"
            "  %108 = and i16 %105, -241\n"
            "  %109 = and i32 %107, 240\n"
            "  %110 = trunc i32 %109 to i16\n"
            "  %111 = lshr i32 %107, 8\n"
            "  %112 = or i16 %110, %108",
        )

    ir = edit_function(ir, "a2dp_set_configure_ind_sbc", select_sbc_rate)
    ir += "\ndeclare i32 @usbpods_sbc_sample_rate(i32)\n"
    codecs = vendor_codecs(lhdc, ldac)
    if not codecs:
        return ir
    # Retain the native OPEN/START/SUSPEND/CLOSE and delay-report handlers.
    base = re.search(r"^@a2dp_sep_ind_sbc = internal constant .+$", ir, re.M)
    if base is None:
        raise ValueError("Missing native Source SEP handlers")
    seps = []
    for name, _ in codecs:
        sep = base[0].split(", align ")[0].replace(
            "@a2dp_sep_ind_sbc = internal", f"@usbpods_{name}_sep ="
        ).replace("@a2dp_getcap_ind_sbc", f"@usbpods_{name}_getcap").replace(
            "@a2dp_set_configure_ind_sbc", f"@usbpods_{name}_setconf"
        )
        seps.append(f"{sep}, align 4")
    ir = replace_once(ir, base[0], base[0] + "\n" + "\n".join(seps))
    ir = edit_function(ir, "__create_a2dp_conn", lambda code: replace_once(
        code,
        "  %60 = load i8, i8* %10, align 2",
        "".join(f"  call void @usbpods_{name}_register(%struct.avdtp* %18, "
                f"%struct._avdtp_sep_ind* @usbpods_{name}_sep)\n" for name, _ in codecs)
        + "  %60 = load i8, i8* %10, align 2",
    ))
    ir = edit_function(ir, "a2dp_channel_open_success", lambda code: replace_once(
        code,
        "  store i16 %0, i16* %96, align 4",
        "  %vendor.session = getelementptr inbounds %struct.a2dp_conn, %struct.a2dp_conn* %26, i32 0, i32 2\n"
        "  %vendor.kind = getelementptr inbounds %struct.a2dp_conn, %struct.a2dp_conn* %26, i32 0, i32 3, i32 0, i32 3\n"
        + "".join(f"  call void @usbpods_{name}_media_open(%struct.avdtp* %vendor.session, "
                  "i8* %vendor.kind)\n" for name, _ in codecs)
        + "  store i16 %0, i16* %96, align 4",
    ))
    return ir + "".join(f"""
declare zeroext i8 @usbpods_{name}_getcap(i8 zeroext, i8*, i8*, i8 zeroext)
declare zeroext i8 @usbpods_{name}_setconf(%struct._avdtp_local_sep*, i8*, i8 zeroext, i8*, i8*)
declare void @usbpods_{name}_register(%struct.avdtp*, %struct._avdtp_sep_ind*)
declare void @usbpods_{name}_media_open(%struct.avdtp*, i8*)
""" for name, _ in codecs)


def avdtp(ir, lhdc=True, ldac=False):
    codecs = vendor_codecs(lhdc, ldac)
    if not codecs:
        return ir
    # Let the native scanner collect an SBC fallback and finish scanning.
    # Run our selector before it reads the final SEP and remote index.
    ir = edit_function(ir, "avdtp_get_capabilities_response", lambda code: replace_once(
        code,
        "  %155 = load %struct._avdtp_local_sep*, %struct._avdtp_local_sep** %8, align 4",
        "".join(f"  call void @usbpods_{name}_select(%struct.avdtp* %0, i8* %1, i32 %2)\n"
                for name, _ in codecs)
        + "  %155 = load %struct._avdtp_local_sep*, %struct._avdtp_local_sep** %8, align 4",
    ))
    exclusion = "".join(
        f"  %vendor.not.{name} = icmp ne i8 %vendor.type, {number}\n"
        for name, number in codecs
    )
    other = "%vendor.not." + codecs[0][0]
    if len(codecs) == 2:
        exclusion += "  %vendor.other = and i1 %vendor.not.lhdc, %vendor.not.ldac\n"
        other = "%vendor.other"
    ir = edit_function(ir, "avdtp_get_capabilities_response", lambda code: replace_once(
        code,
        "  %203 = icmp eq i16 %202, 2",
        "  %vendor.codec = getelementptr inbounds %struct._avdtp_local_sep, %struct._avdtp_local_sep* %155, i32 0, i32 4\n"
        "  %vendor.type = load i8, i8* %vendor.codec, align 1\n"
        + exclusion
        + "  %vendor.scms = icmp eq i16 %202, 2\n"
        + f"  %203 = and i1 {other}, %vendor.scms",
    ))
    ir = edit_function(ir, "avdtp_get_capabilities_response", lambda code: replace_once(
        code,
        "  %219 = icmp eq i8 %218, 0",
        "  %vendor.no_delay = icmp eq i8 %218, 0\n"
        + f"  %vendor.active = xor i1 {other}, true\n"
        + "  %219 = or i1 %vendor.no_delay, %vendor.active",
    ))
    ir = edit_function(ir, "avdtp_getconf_cmd", lambda code: replace_once(
        code,
        "  %25 = load i8, i8* %5, align 1",
        "".join(f"  call void @usbpods_{name}_getconf(%struct._avdtp_local_sep* %15, i8* %8, i8* %5)\n"
                for name, _ in codecs)
        + "  %25 = load i8, i8* %5, align 1",
    ))
    ir = edit_function(ir, "avdtp_packet_handler", lambda code: replace_once(
        code,
        "  %307 = icmp eq i8 %306, 9",
        "".join(f"  call void @usbpods_{name}_retry_sbc(%struct.avdtp* %0, i8 zeroext %306)\n"
                for name, _ in codecs)
        + "  %307 = icmp eq i8 %306, 9",
    ))
    return ir + "".join(f"""
declare void @usbpods_{name}_select(%struct.avdtp*, i8*, i32)
declare void @usbpods_{name}_getconf(%struct._avdtp_local_sep*, i8*, i8*)
declare void @usbpods_{name}_retry_sbc(%struct.avdtp*, i8 zeroext)
""" for name, _ in codecs)


def source(ir, lhdc=True, ldac=False):
    # Reuse the SDK's streaming and backpressure logic. The application
    # supplies the vendor media header, so the SDK prepends only RTP.
    codecs = vendor_codecs(lhdc, ldac)
    if not codecs:
        return ir
    base = re.search(r"^@a2dp_source_sbc_codec = constant .+$", ir, re.M)
    if base is None:
        raise ValueError("Missing native Source codec callbacks")
    definitions = []
    for name, number in codecs:
        vendor = base[0].replace("@a2dp_source_sbc_codec", f"@usbpods_{name}_source_codec", 1)
        vendor = vendor.replace("{ i32 0,", f"{{ i32 {number},", 1)
        vendor = vendor.replace("@__source_codec_init", f"@usbpods_{name}_stream_start", 1)
        definitions.append(vendor.split(", !dbg")[0])
    ir = replace_once(ir, base[0], base[0] + "\n" + "\n".join(definitions))
    used = re.search(r"^@llvm.used = appending global \[(\d+) x i8\*\] \[", ir, re.M)
    if used is None:
        raise ValueError("Missing native Source linker retention list")
    ir = replace_once(
        ir, used[0],
        f"@llvm.used = appending global [{int(used[1]) + len(codecs)} x i8*] ["
        + "".join(f"i8* bitcast (%struct.a2dp_media_codec* @usbpods_{name}_source_codec to i8*), "
                  for name, _ in codecs),
    )
    active = "".join(
        f"  %vendor.is.{name} = icmp eq i8 %vendor.type, {number}\n"
        for name, number in codecs
    )
    condition = "%vendor.is." + codecs[0][0]
    if len(codecs) == 2:
        active += "  %vendor.active = or i1 %vendor.is.lhdc, %vendor.is.ldac\n"
        condition = "%vendor.active"
    ir = edit_function(ir, "a2dp_media_packet_info", lambda code: replace_once(
        code,
        "  %31 = select i1 %29, i8 14, i8 13",
        "  %vendor.codec = getelementptr inbounds %struct.a2dp_conn, %struct.a2dp_conn* %0, i32 0, i32 3, i32 0, i32 3\n"
        "  %vendor.type = load i8, i8* %vendor.codec, align 1\n"
        + active
        + "  %vendor.sbc_len = select i1 %29, i8 14, i8 13\n"
        + f"  %31 = select i1 {condition}, i8 12, i8 %vendor.sbc_len",
    ))
    return ir + "".join(f"\ndeclare i32 @usbpods_{name}_stream_start(i8*)\n" for name, _ in codecs)


def hfp_ag(ir):
    # XAPL sets the support flag before any IPHONEACCEV report. The SDK
    # clears that flag on reuse but leaves the previous peer's level intact.
    return edit_function(ir, "hfp_ag_conn_var_init", lambda code: replace_once(
        code, "  ret void,",
        "  %battery = getelementptr inbounds %struct.hfp_ag_con, %struct.hfp_ag_con* %0, i32 0, i32 4\n"
        "  store i8 -1, i8* %battery, align 1\n"
        "  ret void,",
    ))


def main():
    if len(sys.argv) not in (6, 7):
        raise SystemExit("Usage: extend_lhdc_btstack.py archive output ar opt LHDC [LDAC]")
    archive, output, ar, opt, lhdc = sys.argv[1:6]
    ldac = sys.argv[6] if len(sys.argv) == 7 else "0"
    if lhdc not in ("0", "1") or ldac not in ("0", "1"):
        raise SystemExit("LHDC and LDAC must be 0 or 1")
    lhdc, ldac = lhdc == "1", ldac == "1"
    archive = Path(archive).resolve()
    output = Path(output).resolve()
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SDK_HASH:
        raise SystemExit("WL83 btstack.a has changed. Recheck the USBPods Source hooks before building.")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as directory:
        directory = Path(directory)
        objects = []
        members = [("a2dp.c.o", lambda ir: a2dp(ir, lhdc, ldac)),
                   ("hfp_ag_profile.c.o", hfp_ag)]
        if lhdc or ldac:
            members.extend((("avdtp.c.o", lambda ir: avdtp(ir, lhdc, ldac)),
                            ("a2dp_source.c.o", lambda ir: source(ir, lhdc, ldac))))
        for member, transform in members:
            obj = directory / member
            obj.write_bytes(subprocess.check_output([ar, "p", archive, member]))
            ir = subprocess.check_output([opt, "-S", obj, "-o", "-"], text=True)
            edited = obj.with_suffix(".ll")
            edited.write_text(transform(ir), encoding="utf-8")
            subprocess.run([opt, "-verify", edited, "-o", obj], check=True)
            objects.append(obj)
        # A replacement archive keeps member resolution order and weak
        # symbol behavior identical to the bundled library.
        patched = directory / "btstack.a"
        patched.write_bytes(archive.read_bytes())
        subprocess.run([ar, "r", patched, *objects], check=True)
        patched.replace(output)


if __name__ == "__main__":
    main()
