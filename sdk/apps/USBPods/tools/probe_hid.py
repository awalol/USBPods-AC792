"""Read the Windows vendor HID collection without taking over UART or a browser.

No third-party modules or driver replacement required. Optional --tone sends
a quiet 3-second tone to the named USB audio output, not the system default.
"""
import argparse
import ctypes as c
from ctypes import wintypes as w
import json
import math
import os
import struct
import time

if os.name != "nt":
    raise SystemExit("This hardware probe uses Windows HID APIs")

class GUID(c.Structure):
    _fields_ = [("data1", w.DWORD), ("data2", w.WORD), ("data3", w.WORD), ("data4", c.c_ubyte * 8)]

class Interface(c.Structure):
    _fields_ = [("cbSize", w.DWORD), ("guid", GUID), ("flags", w.DWORD), ("reserved", c.c_size_t)]

hid = c.WinDLL("hid", use_last_error=True)
setup = c.WinDLL("setupapi", use_last_error=True)
kernel = c.WinDLL("kernel32", use_last_error=True)
setup.SetupDiGetClassDevsW.argtypes = [c.POINTER(GUID), w.LPCWSTR, w.HWND, w.DWORD]
setup.SetupDiGetClassDevsW.restype = w.HANDLE
setup.SetupDiEnumDeviceInterfaces.argtypes = [w.HANDLE, c.c_void_p, c.POINTER(GUID), w.DWORD, c.POINTER(Interface)]
setup.SetupDiEnumDeviceInterfaces.restype = w.BOOL
setup.SetupDiGetDeviceInterfaceDetailW.argtypes = [w.HANDLE, c.POINTER(Interface), c.c_void_p, w.DWORD, c.POINTER(w.DWORD), c.c_void_p]
setup.SetupDiGetDeviceInterfaceDetailW.restype = w.BOOL
setup.SetupDiDestroyDeviceInfoList.argtypes = [w.HANDLE]
kernel.CreateFileW.argtypes = [w.LPCWSTR, w.DWORD, w.DWORD, c.c_void_p, w.DWORD, w.DWORD, w.HANDLE]
kernel.CreateFileW.restype = w.HANDLE
kernel.CloseHandle.argtypes = [w.HANDLE]
hid.HidD_GetHidGuid.argtypes = [c.POINTER(GUID)]
hid.HidD_GetPreparsedData.argtypes = [w.HANDLE, c.POINTER(c.c_void_p)]
hid.HidD_GetPreparsedData.restype = w.BOOL
hid.HidD_FreePreparsedData.argtypes = [c.c_void_p]
hid.HidP_GetCaps.argtypes = [c.c_void_p, c.c_void_p]
hid.HidP_GetCaps.restype = w.LONG
hid.HidD_GetFeature.argtypes = [w.HANDLE, c.c_void_p, w.ULONG]
hid.HidD_GetFeature.restype = w.BOOL
hid.HidD_SetFeature.argtypes = [w.HANDLE, c.c_void_p, w.ULONG]
hid.HidD_SetFeature.restype = w.BOOL
invalid = c.c_void_p(-1).value

def open_vendor():
    guid = GUID()
    hid.HidD_GetHidGuid(c.byref(guid))
    devices = setup.SetupDiGetClassDevsW(c.byref(guid), None, None, 0x12)
    if devices == invalid:
        raise c.WinError(c.get_last_error())
    try:
        index = 0
        while True:
            interface = Interface()
            interface.cbSize = c.sizeof(interface)
            if not setup.SetupDiEnumDeviceInterfaces(devices, None, c.byref(guid), index, c.byref(interface)):
                if c.get_last_error() == 259:
                    break
                raise c.WinError(c.get_last_error())
            index += 1
            needed = w.DWORD()
            setup.SetupDiGetDeviceInterfaceDetailW(devices, c.byref(interface), None, 0, c.byref(needed), None)
            buffer = c.create_string_buffer(needed.value)
            c.cast(buffer, c.POINTER(w.DWORD))[0] = 8 if c.sizeof(c.c_void_p) == 8 else 6
            if not setup.SetupDiGetDeviceInterfaceDetailW(devices, c.byref(interface), buffer, needed, None, None):
                continue
            path = c.wstring_at(c.addressof(buffer) + 4)
            if "vid_3654&pid_7926" not in path.lower():
                continue
            handle = kernel.CreateFileW(path, 0, 3, None, 3, 0, None)
            if handle == invalid:
                continue
            data = c.c_void_p()
            try:
                if not hid.HidD_GetPreparsedData(handle, c.byref(data)):
                    raise c.WinError(c.get_last_error())
                caps = (c.c_ushort * 32)()
                if hid.HidP_GetCaps(data, caps) != 0x110000:
                    raise RuntimeError("HID caps unavailable")
                if caps[1] != 0xff00:
                    kernel.CloseHandle(handle)
                    continue
                return handle, caps[4], path
            except Exception:
                kernel.CloseHandle(handle)
                raise
            finally:
                if data.value:
                    hid.HidD_FreePreparsedData(data)
    finally:
        setup.SetupDiDestroyDeviceInfoList(devices)
    raise RuntimeError("USBPods 3654:7926 vendor HID collection not present")

sizes = {3:40,4:16,5:80,6:126,8:241,12:16,13:64}
def get_report(handle, max_size, report_id):
    buffer = (c.c_ubyte * max_size)()
    buffer[0] = report_id
    if not hid.HidD_GetFeature(handle, buffer, max_size):
        raise c.WinError(c.get_last_error())
    if buffer[0] != report_id:
        raise RuntimeError("HID report ID mismatch")
    return bytes(buffer[1:1 + sizes[report_id]])

def decode(status, detail):
    usb_format = struct.unpack_from("<I", status, 12)[0]
    return {"connected":bool(status[1] & 1), "streaming":bool(status[1] & 2),
            "connecting":bool(detail[7]&4), "disconnecting":bool(detail[7]&16), "ready":bool(detail[7]&64),
            "scanning":bool(status[1] & 32), "slot":status[3], "uac":1 if status[9]&4 else 2,
            "usb_sample_rate":usb_format & 0xfffff, "usb_bits":usb_format >> 20,
            "core_temperature_sensor_mv":struct.unpack_from("<H", status, 24)[0] or None,
            "ldac_mode":status[19], "ldac_quality":status[20],
            "ldac_backend_mask":status[21], "ldac_active_mode":status[22],
            "lhdc_mode":status[26], "lhdc_backend_mask":status[27], "lhdc_active_mode":status[23],
            "actual_codec":detail[6], "preference":detail[3], "supported_mask":detail[4],
            "bits":(24 if detail[7]&128 else 16) if detail[6] else 0,
            "sample_rate":struct.unpack_from("<I",detail,8)[0], "bitrate":struct.unpack_from("<I",detail,12)[0],
            "generation":struct.unpack_from("<I",detail,16)[0], "packets":struct.unpack_from("<I",detail,20)[0],
            "busy":struct.unpack_from("<I",detail,24)[0], "overflow":struct.unpack_from("<I",detail,28)[0],
            "channels_mask":hex(struct.unpack_from("<H",detail,48)[0]), "sbc_mode":detail[50],
            "bitpool":detail[51], "channels":detail[52], "frame_samples":struct.unpack_from("<H",detail,56)[0],
            "sdk_result":struct.unpack_from("<i",detail,44)[0], "profile_timeout":bool(detail[59]),
            "command":detail[2], "command_result":detail[1], "token":struct.unpack_from("<H",detail,40)[0],
            "revision":struct.unpack_from("<I",detail,32)[0], "saved_revision":struct.unpack_from("<I",detail,36)[0],
            "peer":":".join(f"{x:02x}" for x in status[32:38]),
            "lhdc_target_kbps":{1:256,2:400,3:500,4:900,5:1000}.get(detail[62]),
            "lhdc_max_rate_id":detail[63]}

def send_command(handle, values):
    if not all(0 <= value <= 255 for value in values):
        raise ValueError("Command bytes must be in 0..255")
    token=(time.monotonic_ns()//1000000)%65535+1
    data=(c.c_ubyte*9)()
    data[0]=2
    data[1:4]=values
    data[7]=token&255
    data[8]=token>>8
    if not hid.HidD_SetFeature(handle,data,9):
        raise c.WinError(c.get_last_error())
    return token

def edge2_report(handle, length, report_id):
    for attempt in range(3):
        try:
            return get_report(handle, length, report_id)
        except OSError as error:
            if error.winerror != 31 or attempt == 2:
                raise
            time.sleep(0.1)


def read_edge2(handle, length, action):
    report_id = 14 if action == 0 else 15
    started = time.monotonic()
    token = send_command(handle, [56, action, 0])
    result = {"report": report_id, "action": action, "token": token}
    while time.monotonic() - started < (15 if action == 0 else 25):
        time.sleep(0.1)
        raw = edge2_report(handle, length, report_id)
        if int.from_bytes(raw[2:4], "little") != token:
            detail = edge2_report(handle, length, 13)
            if (detail[2] == 56 and int.from_bytes(detail[40:42], "little") == token
                    and detail[1] not in (0, 1)):
                result["command_error"] = detail[1]
                break
            continue
        if raw[35 if action == 0 else 10] != action:
            raise RuntimeError("EDGE 2 request replaced during readback")
        if raw[1] == 1:
            continue
        result["result"] = raw[1]
        if not raw[1]:
            if action == 0:
                result.update(battery=raw[10], anc=raw[11],
                              firmware=raw[19:35].split(b"\0")[0].decode(errors="replace"))
            else:
                result.update(presets=list(raw[12:12+raw[11]]), active=raw[45], bands=raw[46])
        break
    else:
        raise RuntimeError(f"EDGE 2 report {report_id} timed out")
    result["elapsed_ms"] = round((time.monotonic() - started) * 1000)
    print(json.dumps(result))
    return result.get("result") == 0


def audio_outputs():
    winmm = c.WinDLL("winmm")
    class Caps(c.Structure):
        _fields_=[("mid",w.WORD),("pid",w.WORD),("version",w.DWORD),("name",w.WCHAR*32),
                  ("formats",w.DWORD),("channels",w.WORD),("reserved",w.WORD),("support",w.DWORD)]
    winmm.waveOutGetDevCapsW.argtypes=[c.c_size_t,c.POINTER(Caps),w.UINT]
    result=[]
    for index in range(winmm.waveOutGetNumDevs()):
        caps=Caps()
        if not winmm.waveOutGetDevCapsW(index,c.byref(caps),c.sizeof(caps)):
            result.append((index,caps.name))
    return result

def tone(name):
    candidates=[(i,n) for i,n in audio_outputs() if name.casefold() in n.casefold()]
    if len(candidates)!=1:
        raise RuntimeError("Specify a unique output with --tone; available="+repr(audio_outputs()))
    index,full_name=candidates[0]
    winmm=c.WinDLL("winmm")
    class Format(c.Structure):
        _fields_=[("tag",w.WORD),("channels",w.WORD),("rate",w.DWORD),("avg",w.DWORD),
                  ("align",w.WORD),("bits",w.WORD),("size",w.WORD)]
    class Header(c.Structure):
        _fields_=[("data",c.c_void_p),("length",w.DWORD),("recorded",w.DWORD),("user",c.c_size_t),
                  ("flags",w.DWORD),("loops",w.DWORD),("next",c.c_void_p),("reserved",c.c_size_t)]
    winmm.waveOutOpen.argtypes=[c.POINTER(w.HANDLE),w.UINT,c.POINTER(Format),c.c_size_t,c.c_size_t,w.DWORD]
    for function in ("waveOutPrepareHeader","waveOutWrite","waveOutUnprepareHeader"):
        getattr(winmm,function).argtypes=[w.HANDLE,c.POINTER(Header),w.UINT]
    for function in ("waveOutReset","waveOutClose"):
        getattr(winmm,function).argtypes=[w.HANDLE]
    fmt=Format(1,2,48000,192000,4,16,0)
    handle=w.HANDLE()
    error=winmm.waveOutOpen(c.byref(handle),index,c.byref(fmt),0,0,0)
    if error:
        raise RuntimeError(f"waveOutOpen failed: {error}")
    samples=(c.c_short*(48000*3*2))()
    for i in range(48000*3):
        value=int(1200*math.sin(2*math.pi*440*i/48000))  # ~4% full scale
        samples[i*2]=samples[i*2+1]=value
    header=Header(c.addressof(samples),c.sizeof(samples),0,0,0,0,None,0)
    try:
        error=winmm.waveOutPrepareHeader(handle,c.byref(header),c.sizeof(header))
        if error: raise RuntimeError(f"waveOutPrepareHeader failed: {error}")
        error=winmm.waveOutWrite(handle,c.byref(header),c.sizeof(header))
        if error: raise RuntimeError(f"waveOutWrite failed: {error}")
        deadline=time.monotonic()+6
        while not header.flags & 1 and time.monotonic()<deadline:
            time.sleep(.05)
        if not header.flags & 1: raise RuntimeError("USB audio write timed out")
        print(json.dumps({"tone_output":full_name,"seconds":3,"rate":48000}))
    finally:
        winmm.waveOutReset(handle)
        winmm.waveOutUnprepareHeader(handle,c.byref(header),c.sizeof(header))
        winmm.waveOutClose(handle)

parser=argparse.ArgumentParser()
parser.add_argument("--watch",type=int,default=1,help="Number of one-second status samples")
parser.add_argument("--tone",help="Unique Windows audio output name; sends 3s quiet tone")
parser.add_argument("--list-audio",action="store_true")
commands=parser.add_mutually_exclusive_group()
commands.add_argument("--edge2-read",action="store_true",help="Read EDGE 2 status and EQ with timed asynchronous replies")
commands.add_argument("--command",type=int,nargs=3,metavar=("OP","VALUE","EXTRA"),
                    help="Send an 8-byte command feature (same protocol as the web UI)")
args=parser.parse_args()
if args.list_audio:
    print(json.dumps(audio_outputs(),ensure_ascii=False))
else:
    handle,length,path=open_vendor()
    try:
        version=get_report(handle,length,4)
        caps=get_report(handle,length,12)
        assert caps[0]==1 and caps[2]==3 and caps[5]&15==0
        print(json.dumps({"device":path,"feature_report_max":length,"version":version[2:].split(b"\0")[0].decode(),
                          "platform":caps[2],"caps":list(caps[4:7])}))
        if args.edge2_read:
            status = edge2_report(handle, length, 3)
            if status[31] != 2:
                raise SystemExit("EDGE 2 control is not ready")
            sizes.update({14: 36, 15: 147})
            status_ok = read_edge2(handle, length, 0)
            if not status[38]:
                raise SystemExit("This firmware does not support EDGE 2 tuning")
            eq_ok = read_edge2(handle, length, 8)
            if not status_ok or not eq_ok:
                raise SystemExit("EDGE 2 readback incomplete")
            if not args.watch and not args.tone:
                raise SystemExit(0)
        else:
            # Exercise all baseline reports, including transfers larger than EP0.
            for report_id in sizes:
                get_report(handle, length, report_id)
        saved_slots=get_report(handle,length,5)
        print(json.dumps({"slots":[{"slot":i+1,"valid":bool(saved_slots[1+i*39]),
                                   "address":":".join(f"{x:02x}" for x in saved_slots[2+i*39:8+i*39]),
                                   "name":saved_slots[8+i*39:40+i*39].split(b"\0")[0].decode("utf-8",errors="replace")}
                                  for i in range(2)]}))
        if args.command:
            print(json.dumps({"submitted_command":args.command,"token":send_command(handle,args.command)}))
            time.sleep(.15)
        if args.tone: tone(args.tone)
        count=0 if args.command and args.command[0]==7 else args.watch
        for i in range(count):
            print(json.dumps(decode(get_report(handle,length,3),get_report(handle,length,13))))
            found=get_report(handle,length,6)
            if found[0]:
                print(json.dumps({"scan":[{"index":j,"rssi":struct.unpack_from("b",found,7+j*31)[0],
                                          "name":found[8+j*31:32+j*31].split(b"\0")[0].decode("utf-8",errors="replace")}
                                         for j in range(min(found[0],4))]}))
            if i+1<args.watch: time.sleep(1)
    finally:
        kernel.CloseHandle(handle)
