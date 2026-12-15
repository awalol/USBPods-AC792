import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {command,status,detail,temperatureDeviceId,LHDC_RATE_OP,lhdcRates,codecParameters,slots,scan,hidPayload,hidTransport,usbTransport} from "../web/protocol.mjs";
async function fixture(id) {return new Uint8Array(await readFile(new URL(`./fixtures/report-${id}.bin`,import.meta.url)))}
const s=status(await fixture(3)), d=detail(await fixture(13)), saved=slots(await fixture(5)), found=scan(await fixture(6));
assert.equal(temperatureDeviceId(await fixture(12)),"1234567889abcdef");
assert.equal(s.slot,2);assert.equal(s.codec,1);assert.equal(s.uac,1);
assert.equal(s.button,4);assert.equal(s.longButton,1);
assert.equal(s.txPower,255);
assert.equal(s.rfSwitch,0);
assert.equal(s.usbRate,96000);assert.equal(s.usbBits,24);
assert.equal(s.ldacMode,1);assert.equal(s.ldacQuality,2);
assert.equal(s.ldacBackendMask,3);assert.equal(s.ldacActiveMode,0);
const oldStatus=await fixture(3);oldStatus.fill(0,19,23);
assert.equal(status(oldStatus).ldacBackendMask,0);
assert.equal(s.peer,"06:05:04:03:02:01");
assert.equal(d.preference,4);assert.equal(d.supported,0x2a);assert.equal(d.actual,1);
assert.equal(d.rate,48000);assert.equal(d.bitpool,53);assert.equal(d.nchannels,2);
assert.equal(d.bits,16);
const s24Detail=await fixture(13);s24Detail[6]=5;s24Detail[7]|=128;
assert.equal(detail(s24Detail).bits,24);
assert.equal(d.frameSamples,128);assert.equal(d.bitrate,357000);assert.equal(d.fallback,true);
assert.equal(lhdcRates[d.lhdcRate],1000);
assert.equal(lhdcRates[d.lhdcMaxRate],1000);
const legacyDetail=await fixture(13);legacyDetail[63]=0;legacyDetail[62]=2;
assert.equal(lhdcRates[detail(legacyDetail).lhdcMaxRate],400);
legacyDetail[62]=0;
assert.equal(detail(legacyDetail).lhdcRate,0);
legacyDetail[62]=255;
assert.equal(detail(legacyDetail).lhdcRate,0);
assert.deepEqual(Array.from(command(LHDC_RATE_OP,2)),[51,2,0,0,0,0,0,0]);
assert.match(codecParameters(d),/^SBC .*bitpool=53 .*samples\/frame=128$/);
assert.equal(codecParameters({...d,actual:5,frameSamples:240}),"samples/frame=240");
assert.equal(codecParameters({...d,actual:0}),"");
assert.equal(d.revision,d.saved);assert.equal(s.volume,50);
assert.equal(saved[1].name,"MOONDROP EDGE 2");assert.equal(saved[1].address,s.peer);
assert.equal(found[0].rssi,-25);assert.equal(found[0].address,s.peer);
assert.throws(()=>status(new Uint8Array(39)),/长度/);
assert.throws(()=>detail(new Uint8Array(64)),/版本/);
assert.throws(()=>scan(new Uint8Array(126).fill(9)),/数量/);
assert.throws(()=>command(26,256),/范围/);
assert.deepEqual(Array.from(command(49,4,0,0x1234)),[49,4,0,0,0,0,0x34,0x12]);
assert.deepEqual(Array.from(command(49,4,0,0x1234,0xabcd)),[49,4,0,0,0xcd,0xab,0x34,0x12]);
const payload=await fixture(3), framed=new Uint8Array(41);framed[0]=3;framed.set(payload,1);
const wrapped=new Uint8Array(48);wrapped.set(framed,5); /* nonzero DataView byteOffset */
assert.equal(status(hidPayload(3,new DataView(wrapped.buffer,5,41))).codec,1);
assert.throws(()=>hidPayload(4,new DataView(framed.buffer)),/report ID/);
const padded=new Uint8Array(242);padded.set(framed);
assert.equal(status(hidPayload(3,new DataView(padded.buffer))).codec,1);
assert.throws(()=>hidPayload(3,new DataView(padded.buffer,0,40)),/长度/);
let hidSet;
const hid=hidTransport({opened:true,receiveFeatureReport:async()=>new DataView(framed.buffer),
  sendFeatureReport:async(id,data)=>{assert.equal(id,2);assert.equal(data.length,8);hidSet=data}});
assert.equal(status(await hid.get(3)).peer,s.peer);await hid.set(command(16));assert.equal(hidSet[0],16);
let claimed, usbSet;
const usb=usbTransport({opened:true,configuration:{interfaces:[{interfaceNumber:3,alternates:[{interfaceClass:255,endpoints:[]}]}]},
  claimInterface:async itf=>claimed=itf,
  controlTransferIn:async(req,len)=>{assert.equal(req.index,3);assert.equal(req.request,16);assert.equal(len,40);
    return {status:"ok",data:new DataView(payload.buffer,payload.byteOffset,payload.byteLength)}},
  controlTransferOut:async(req,data)=>{assert.equal(req.value,2);assert.equal(req.request,17);usbSet=data;return{status:"ok"}}});
await usb.open();assert.equal(claimed,3);assert.equal(status(await usb.get(3)).codec,1);
await usb.set(command(15,0));assert.equal(usbSet.length,8);assert.equal(usbSet[0],15);
console.log("PASS: firmware fixtures decoded by actual frontend, ID framing/DataView offsets, report bounds, tokens and both transports");
