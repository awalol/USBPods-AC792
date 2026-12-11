"""Exercise the real Sony LDAC encoder and optional FFT MDCT adapter on host.

The hardware stub models a complex, unnormalised forward FFT. It verifies
adapter mathematics and fallback handling; it does not verify WL83 hardware.
All temporary files stay under tmp/ldac-port/host-test.
"""

import ctypes
import math
from pathlib import Path
import random
import shutil
import struct
import subprocess
import threading


ROOT = Path(__file__).resolve().parents[4]
APP = ROOT / "sdk/apps/USBPods"
LDAC = APP / "third_party/ldac"
OUT = ROOT / "tmp/ldac-port/host-test"

MODEL = r"""
#include <math.h>
#include <stdlib.h>
static int broken;
void model_broken(int value) { broken = value; }
unsigned hw_fft_config(int n, int log2n, int same, int inverse, int real) {
    if (n != (1<<log2n) || same || inverse || real) abort();
    return (unsigned)n;
}
void hw_fft_run(unsigned n, const int *in, int *out) {
    double real[512], imag[512];
    if (n != 256 && n != 512) abort();
    if (broken) { for(unsigned i=0;i<2*n;i++)out[i]=0; return; }
    for(unsigned i=0;i<n;i++) { real[i]=in[2*i]; imag[i]=in[2*i+1]; }
    for(unsigned i=1,j=0;i<n;i++) {
        unsigned bit=n>>1;
        for(;j&bit;bit>>=1)j^=bit;
        j^=bit;
        if(i<j){double v=real[i];real[i]=real[j];real[j]=v;
                v=imag[i];imag[i]=imag[j];imag[j]=v;}
    }
    for(unsigned len=2;len<=n;len<<=1) {
        double angle=-6.283185307179586476925286766559/len;
        double cr=cos(angle), ci=sin(angle);
        for(unsigned start=0;start<n;start+=len) {
            double wr=1,wi=0;
            for(unsigned j=0;j<len/2;j++) {
                unsigned a=start+j,b=a+len/2;
                double tr=wr*real[b]-wi*imag[b],ti=wr*imag[b]+wi*real[b];
                real[b]=real[a]-tr;imag[b]=imag[a]-ti;
                real[a]+=tr;imag[a]+=ti;
                double old=wr;wr=wr*cr-wi*ci;wi=old*ci+wi*cr;
            }
        }
    }
    for(unsigned i=0;i<n;i++) {
        if(fabs(real[i])>=268435456.0 || fabs(imag[i])>=268435456.0)abort();
        out[2*i]=(int)llround(real[i]);out[2*i+1]=(int)llround(imag[i]);
    }
}
"""


def compile_encoder(name, hardware):
    compiler = shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        raise SystemExit("Install a host C compiler (gcc/clang) to run this test.")
    target = OUT / (name + (".dll" if __import__("os").name == "nt" else ".so"))
    command = [
        compiler, "-std=c99", "-shared", "-O2", "-fwrapv", "-fPIC",
        "-DUSBPODS_LDAC_HOST_TEST=1",
        "-I" + str(LDAC / "src"), "-I" + str(LDAC / "inc"),
        str(LDAC / "src/ldaclib.c"), str(LDAC / "src/ldacBT.c"),
        str(APP / "audio/ldac_encoder.c"),
    ]
    if hardware:
        command += ["-DUSBPODS_LDAC_HW_FFT=1", "-DUSBPODS_LDAC_HOST_TEST=1",
                    str(OUT / "fft_model.c")]
    subprocess.run(command + ["-o", str(target), "-lm"], check=True)
    dll = ctypes.CDLL(str(target))
    dll.usbpods_ldac_encoder_create.argtypes = [ctypes.c_uint] * 6
    dll.usbpods_ldac_encoder_create.restype = ctypes.c_void_p
    dll.usbpods_ldac_encoder_destroy.argtypes = [ctypes.c_void_p]
    dll.usbpods_ldac_encoder_encode.argtypes = [
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint,
        ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint),
        ctypes.POINTER(ctypes.c_uint),
    ]
    dll.usbpods_ldac_encoder_active_backend.argtypes = [ctypes.c_void_p]
    dll.usbpods_ldac_encoder_bitrate.argtypes = [ctypes.c_void_p]
    dll.usbpods_ldac_encoder_error.argtypes = [ctypes.c_void_p]
    dll.usbpods_ldac_centroid_host.argtypes = [ctypes.POINTER(ctypes.c_float), ctypes.c_int]
    dll.usbpods_ldac_centroid_host.restype = ctypes.c_float
    if hardware:
        dll.usbpods_ldac_encoder_check_transform.argtypes = [ctypes.c_void_p] * 4
    return dll


def transport_frames(data, expected_count, rate):
    cursor = 0
    count = 0
    while cursor < len(data):
        assert data[cursor] == 0xAA, (cursor, data[cursor])
        header = (data[cursor+1] << 8) | data[cursor+2]
        sf = header >> 13
        channels = (header >> 11) & 3
        size = ((header >> 2) & 0x1FF) + 1
        assert sf == {44100: 0, 48000: 1, 96000: 3}[rate], sf
        assert channels == 2, channels
        cursor += 3 + size
        count += 1
    assert cursor == len(data), (cursor, len(data))
    assert count == expected_count, (count, expected_count)


def test_stream(dll, rate, bits, quality, mode, mtu=990):
    encoder = dll.usbpods_ldac_encoder_create(rate, bits, 2, mode, quality, mtu)
    assert encoder
    try:
        assert dll.usbpods_ldac_encoder_active_backend(encoder) == mode
        wanted = (909000, 606000, 303000) if rate == 44100 else (990000, 660000, 330000)
        assert dll.usbpods_ldac_encoder_bitrate(encoder) == wanted[quality]
        encoded = ctypes.create_string_buffer(1024)
        used, length, frames = ctypes.c_uint(), ctypes.c_uint(), ctypes.c_uint()
        packet_count = frame_count = 0
        stream = bytearray()
        for tick in range(64):
            samples = []
            for i in range(128):
                phase = 2*math.pi*997*(tick*128+i)/rate
                full = (1 << (bits-1))-1
                for amplitude in (0.65, 0.35):
                    value = int(full*amplitude*math.sin(phase))
                    samples.append(value.to_bytes(bits//8, "little", signed=True))
            pcm = ctypes.create_string_buffer(b"".join(samples))
            result = dll.usbpods_ldac_encoder_encode(
                encoder, pcm, encoded, mtu,
                ctypes.byref(used), ctypes.byref(length), ctypes.byref(frames))
            assert result == 0, dll.usbpods_ldac_encoder_error(encoder)
            assert used.value == 128*2*(bits//8)
            if length.value:
                assert frames.value > 0 and length.value <= mtu
                transport_frames(encoded.raw[:length.value], frames.value, rate)
                packet_count += 1
                frame_count += frames.value
                stream.extend(encoded.raw[:length.value])
        for _ in range(10):
            result = dll.usbpods_ldac_encoder_encode(
                encoder, None, encoded, mtu,
                ctypes.byref(used), ctypes.byref(length), ctypes.byref(frames))
            assert result == 0
            assert used.value == 0 and length.value <= mtu
            if length.value:
                transport_frames(encoded.raw[:length.value], frames.value, rate)
                stream.extend(encoded.raw[:length.value])
        assert packet_count > 0 and frame_count > 0
        print(f"stream {rate} Hz/{bits}bit q={quality} mode={mode}: "
              f"mtu={mtu} {packet_count} packets/{frame_count} frames")
        return bytes(stream)
    finally:
        dll.usbpods_ldac_encoder_destroy(encoder)


def test_math(dll, rate):
    encoder = dll.usbpods_ldac_encoder_create(rate, 24, 2, 1, 0, 990)
    assert encoder and dll.usbpods_ldac_encoder_active_backend(encoder) == 1
    n = 256 if rate == 96000 else 128
    array = ctypes.c_float
    rng = random.Random(7925)
    signals = [
        [0.0]*(2*n),
        [-32768.0]*(2*n),
        [32767.0 if i == n//2 else 0.0 for i in range(2*n)],
        [32767.0 if i % 2 else -32768.0 for i in range(2*n)],
        [32767.0*math.sin(2*math.pi*997*i/rate) for i in range(2*n)],
        [rng.uniform(-32768, 32767) for _ in range(2*n)],
        [rng.uniform(-1/256, 1/256) for _ in range(2*n)],
    ]
    try:
        max_error = 0.0
        for signal in signals:
            source = (array*(2*n))(*signal)
            software, accelerated = (array*n)(), (array*n)()
            assert dll.usbpods_ldac_encoder_check_transform(
                encoder, source, software, accelerated) == 1
            error = max(abs(a-b) for a, b in zip(software, accelerated))
            peak = max(abs(a) for a in software)
            assert error <= 0.02 + peak*0.00002, (rate, error, peak)
            max_error = max(error, max_error)
        print(f"FFT model vs Sony MDCT n={n}: max abs error {max_error:.8f}")
    finally:
        dll.usbpods_ldac_encoder_destroy(encoder)


def test_centroid(dll):
    """Check the real centroid with silence, subnormals and threshold edges."""
    def run(values):
        data = (ctypes.c_float*len(values))(*values)
        return dll.usbpods_ldac_centroid_host(data, len(values))
    assert run([0.0]*128) == 0.0
    assert run([struct.unpack("<f", struct.pack("<I", 1))[0]]*128) == 0.0
    assert run([1e-12]*128) == 0.0
    for value in (1e-6, 1e-3, 1.0, 32768.0):
        assert abs(run([value]*128)-63.5) <= 0.0001
    impulse = [0.0]*128
    impulse[37] = 1.0
    assert run(impulse) == 37.0
    print("centroid silence/subnormal/near-zero/normal spectra: PASS")


def test_silence(dll, rate, bits, mode):
    encoder = dll.usbpods_ldac_encoder_create(rate, bits, 2, mode, 0, 646)
    assert encoder
    try:
        data = ctypes.create_string_buffer(128*2*(bits//8))
        out = ctypes.create_string_buffer(1024)
        used, length, frames = ctypes.c_uint(), ctypes.c_uint(), ctypes.c_uint()
        packets = 0
        for _ in range(16):
            assert dll.usbpods_ldac_encoder_encode(
                encoder, data, out, 646, ctypes.byref(used),
                ctypes.byref(length), ctypes.byref(frames)) == 0
            assert used.value == 128*2*(bits//8)
            if length.value:
                transport_frames(out.raw[:length.value], frames.value, rate)
                packets += 1
        assert packets > 0
    finally:
        dll.usbpods_ldac_encoder_destroy(encoder)


def test_concurrent_owners(dll):
    """Rebuild/self-test encoders while existing SW/HW encoders consume PCM."""
    start = threading.Barrier(2)
    failures = []

    def worker():
        try:
            encoders = [
                dll.usbpods_ldac_encoder_create(48000,16,2,mode,0,646)
                for mode in (0,1)]
            for mode, encoder in enumerate(encoders):
                assert encoder and dll.usbpods_ldac_encoder_active_backend(encoder) == mode
            data = ctypes.create_string_buffer(
                b"".join(struct.pack("<h", (i*7919 % 60001)-30000) for i in range(256)))
            out = ctypes.create_string_buffer(1024)
            used, length, frames = ctypes.c_uint(), ctypes.c_uint(), ctypes.c_uint()
            start.wait(timeout=10)
            try:
                for index in range(600):
                    encoder = encoders[index % 2]
                    assert dll.usbpods_ldac_encoder_encode(
                        encoder, data, out, 646, ctypes.byref(used),
                        ctypes.byref(length), ctypes.byref(frames)) == 0
                    assert used.value == 512
                    if length.value:
                        transport_frames(out.raw[:length.value], frames.value, 48000)
            finally:
                for encoder in encoders:
                    dll.usbpods_ldac_encoder_destroy(encoder)
        except BaseException as error:
            failures.append(error)

    def rebuilder():
        try:
            start.wait(timeout=10)
            for index in range(80):
                rate = 96000 if index % 2 else 48000
                encoder = dll.usbpods_ldac_encoder_create(rate,24,2,1,0,646)
                assert encoder and dll.usbpods_ldac_encoder_active_backend(encoder) == 1
                dll.usbpods_ldac_encoder_destroy(encoder)
        except BaseException as error:
            failures.append(error)

    threads = [threading.Thread(target=worker), threading.Thread(target=rebuilder)]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join(timeout=30)
        assert not thread.is_alive(), "encoder/rebuilder did not finish"
    assert not failures, failures
    print("single SW/HW encoder worker concurrent with 80 self-test rebuilds: PASS")


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    (OUT / "fft_model.c").write_text(MODEL, encoding="utf-8")
    software = compile_encoder("software", False)
    hardware = compile_encoder("hardware-model", True)
    assert software.usbpods_ldac_encoder_backend_supported_mask() == 1
    assert hardware.usbpods_ldac_encoder_backend_supported_mask() == 3
    test_centroid(software)
    test_centroid(hardware)
    for args in [
        (32000,16,2,0,0,990), (48000,32,2,0,0,990),
        (48000,16,1,0,0,990), (48000,16,2,2,0,990),
        (48000,16,2,255,0,990), (48000,16,2,0,3,990),
        (48000,16,2,0,0,329),
    ]:
        assert not hardware.usbpods_ldac_encoder_create(*args)
    assert not software.usbpods_ldac_encoder_create(48000,16,2,1,0,990)
    for rate in (44100,48000,96000):
        test_math(hardware, rate)
        for bits in (16,24):
            test_silence(software, rate, bits, 0)
            test_silence(hardware, rate, bits, 1)
            for quality in (0,1,2):
                large = test_stream(software, rate, bits, quality, 0)
                test_stream(hardware, rate, bits, quality, 1)
                small = test_stream(software, rate, bits, quality, 0, 646)
                minimum = test_stream(software, rate, bits, quality, 0,
                                      (330,220,110)[quality])
                assert large == small == minimum, "MTU repacketization lost/reordered frames"
    hardware.model_broken(1)
    encoder = hardware.usbpods_ldac_encoder_create(48000,16,2,1,0,990)
    assert encoder and hardware.usbpods_ldac_encoder_active_backend(encoder) == 0
    hardware.usbpods_ldac_encoder_destroy(encoder)
    hardware.model_broken(0)
    test_concurrent_owners(hardware)
    print("PASS: real LDAC software, modelled FFT adapter, framing, settings, fallback")


if __name__ == "__main__":
    main()
