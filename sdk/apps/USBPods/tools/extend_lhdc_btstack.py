"""Add USBPods' Source format selection and optional LHDC V5 to WL83 A2DP."""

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


def a2dp(ir, lhdc):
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
    if not lhdc:
        return ir
    # Retain the native OPEN/START/SUSPEND/CLOSE and delay-report handlers.
    base = re.search(r"^@a2dp_sep_ind_sbc = internal constant .+$", ir, re.M)
    if base is None:
        raise ValueError("Missing native Source SEP handlers")
    sep = base[0].split(", align ")[0].replace(
        "@a2dp_sep_ind_sbc = internal", "@usbpods_lhdc_sep ="
    ).replace("@a2dp_getcap_ind_sbc", "@usbpods_lhdc_getcap").replace(
        "@a2dp_set_configure_ind_sbc", "@usbpods_lhdc_setconf"
    )
    ir = replace_once(ir, base[0], f"{base[0]}\n{sep}, align 4")
    ir = edit_function(ir, "__create_a2dp_conn", lambda code: replace_once(
        code,
        "  %60 = load i8, i8* %10, align 2",
        "  call void @usbpods_lhdc_register(%struct.avdtp* %18, %struct._avdtp_sep_ind* @usbpods_lhdc_sep)\n"
        "  %60 = load i8, i8* %10, align 2",
    ))
    ir = edit_function(ir, "a2dp_channel_open_success", lambda code: replace_once(
        code,
        "  store i16 %0, i16* %96, align 4",
        "  %lhdc.session = getelementptr inbounds %struct.a2dp_conn, %struct.a2dp_conn* %26, i32 0, i32 2\n"
        "  %lhdc.kind = getelementptr inbounds %struct.a2dp_conn, %struct.a2dp_conn* %26, i32 0, i32 3, i32 0, i32 3\n"
        "  call void @usbpods_lhdc_media_open(%struct.avdtp* %lhdc.session, i8* %lhdc.kind)\n"
        "  store i16 %0, i16* %96, align 4",
    ))
    return ir + """
declare zeroext i8 @usbpods_lhdc_getcap(i8 zeroext, i8*, i8*, i8 zeroext)
declare zeroext i8 @usbpods_lhdc_setconf(%struct._avdtp_local_sep*, i8*, i8 zeroext, i8*, i8*)
declare void @usbpods_lhdc_register(%struct.avdtp*, %struct._avdtp_sep_ind*)
declare void @usbpods_lhdc_media_open(%struct.avdtp*, i8*)
"""


def avdtp(ir):
    # Let the native scanner collect an SBC fallback and finish scanning.
    # Run our selector before it reads the final SEP and remote index.
    ir = edit_function(ir, "avdtp_get_capabilities_response", lambda code: replace_once(
        code,
        "  %155 = load %struct._avdtp_local_sep*, %struct._avdtp_local_sep** %8, align 4",
        "  call void @usbpods_lhdc_select(%struct.avdtp* %0, i8* %1, i32 %2)\n"
        "  %155 = load %struct._avdtp_local_sep*, %struct._avdtp_local_sep** %8, align 4",
    ))
    ir = edit_function(ir, "avdtp_get_capabilities_response", lambda code: replace_once(
        code,
        "  %203 = icmp eq i16 %202, 2",
        "  %lhdc.codec = getelementptr inbounds %struct._avdtp_local_sep, %struct._avdtp_local_sep* %155, i32 0, i32 4\n"
        "  %lhdc.type = load i8, i8* %lhdc.codec, align 1\n"
        "  %lhdc.other = icmp ne i8 %lhdc.type, 12\n"
        "  %lhdc.scms = icmp eq i16 %202, 2\n"
        "  %203 = and i1 %lhdc.other, %lhdc.scms",
    ))
    ir = edit_function(ir, "avdtp_get_capabilities_response", lambda code: replace_once(
        code,
        "  %219 = icmp eq i8 %218, 0",
        "  %lhdc.no_delay = icmp eq i8 %218, 0\n"
        "  %lhdc.vendor = xor i1 %lhdc.other, true\n"
        "  %219 = or i1 %lhdc.no_delay, %lhdc.vendor",
    ))
    ir = edit_function(ir, "avdtp_getconf_cmd", lambda code: replace_once(
        code,
        "  %25 = load i8, i8* %5, align 1",
        "  call void @usbpods_lhdc_getconf(%struct._avdtp_local_sep* %15, i8* %8, i8* %5)\n"
        "  %25 = load i8, i8* %5, align 1",
    ))
    ir = edit_function(ir, "avdtp_packet_handler", lambda code: replace_once(
        code,
        "  %307 = icmp eq i8 %306, 9",
        "  call void @usbpods_lhdc_retry_sbc(%struct.avdtp* %0, i8 zeroext %306)\n"
        "  %307 = icmp eq i8 %306, 9",
    ))
    return ir + """
declare void @usbpods_lhdc_select(%struct.avdtp*, i8*, i32)
declare void @usbpods_lhdc_getconf(%struct._avdtp_local_sep*, i8*, i8*)
declare void @usbpods_lhdc_retry_sbc(%struct.avdtp*, i8 zeroext)
"""


def source(ir):
    # Reuse the SDK's streaming and backpressure logic. The application
    # supplies the LHDC media header, so the SDK prepends only RTP.
    base = re.search(r"^@a2dp_source_sbc_codec = constant .+$", ir, re.M)
    if base is None:
        raise ValueError("Missing native Source codec callbacks")
    vendor = base[0].replace("@a2dp_source_sbc_codec", "@usbpods_lhdc_source_codec", 1)
    vendor = vendor.replace("{ i32 0,", "{ i32 12,", 1)
    vendor = vendor.replace("@__source_codec_init", "@usbpods_lhdc_stream_start", 1)
    vendor = vendor.split(", !dbg")[0]
    ir = replace_once(ir, base[0], f"{base[0]}\n{vendor}")
    used = re.search(r"^@llvm.used = appending global \[(\d+) x i8\*\] \[", ir, re.M)
    if used is None:
        raise ValueError("Missing native Source linker retention list")
    ir = replace_once(
        ir, used[0],
        f"@llvm.used = appending global [{int(used[1]) + 1} x i8*] "
        "[i8* bitcast (%struct.a2dp_media_codec* @usbpods_lhdc_source_codec to i8*), ",
    )
    ir = edit_function(ir, "a2dp_media_packet_info", lambda code: replace_once(
        code,
        "  %31 = select i1 %29, i8 14, i8 13",
        "  %lhdc.codec = getelementptr inbounds %struct.a2dp_conn, %struct.a2dp_conn* %0, i32 0, i32 3, i32 0, i32 3\n"
        "  %lhdc.type = load i8, i8* %lhdc.codec, align 1\n"
        "  %lhdc.active = icmp eq i8 %lhdc.type, 12\n"
        "  %lhdc.sbc_len = select i1 %29, i8 14, i8 13\n"
        "  %31 = select i1 %lhdc.active, i8 12, i8 %lhdc.sbc_len",
    ))
    return ir + "\ndeclare i32 @usbpods_lhdc_stream_start(i8*)\n"


def main():
    archive, output, ar, opt, lhdc = sys.argv[1:]
    archive = Path(archive).resolve()
    output = Path(output).resolve()
    if hashlib.sha256(archive.read_bytes()).hexdigest() != SDK_HASH:
        raise SystemExit("WL83 btstack.a has changed. Recheck the USBPods Source hooks before building.")
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output.parent) as directory:
        directory = Path(directory)
        objects = []
        members = [("a2dp.c.o", lambda ir: a2dp(ir, lhdc == "1"))]
        if lhdc == "1":
            members.extend((("avdtp.c.o", avdtp), ("a2dp_source.c.o", source)))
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
