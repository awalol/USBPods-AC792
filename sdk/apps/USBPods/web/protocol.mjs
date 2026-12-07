export const VID = 0x3654, PID = 0x7926;
export const codecNames = ["自动", "SBC", "AAC-LC", "LDAC", "AAC-ELD", "LHDC V5"];
export const LHDC_RATE_OP = 51;
export const lhdcRates = {1:256,2:400,3:500,4:900,5:1000};
export const results = ["已执行", "等待执行", "参数错误", "未实现", "设备忙", "请求失败", "蓝牙未就绪"];
export const reports = {3:40,4:16,5:80,6:126,8:241,12:16,13:64};
export const reasons = ["", "", "SDK 缺少 AAC Source 协商与 LATM 发送接口",
  "缺少 pi32v2 LDAC 编码库及 vendor Source 接口",
  "缺少 pi32v2 AAC-ELD 编码库及 Source 接口",
  "固件构建未启用 LHDC V5"];
export function command(op, value = 0, extra = 0, token = 0, sessionTag = 0) {
  if (![op,value,extra].every(x => Number.isInteger(x) && x >= 0 && x <= 255))
    throw new Error("命令参数超出范围");
  const data = new Uint8Array(8);
  data[0]=op; data[1]=value; data[2]=extra;
  data[4]=sessionTag&255; data[5]=(sessionTag>>>8)&255;
  data[6]=token&255; data[7]=(token>>>8)&255;
  return data;
}
function view(data, size) {
  const d = data instanceof DataView ? data : new DataView(data.buffer, data.byteOffset, data.byteLength);
  if (d.byteLength !== size) throw new Error(`响应长度 ${d.byteLength}，应为 ${size}`);
  return d;
}
export function hidPayload(id, data) {
  const d = data instanceof DataView ? data : new DataView(data.buffer, data.byteOffset, data.byteLength);
  const expected=reports[id]+1;
  // Windows HID APIs may return the collection's maximum Feature length,
  // padded after this report's payload. The ID and minimum size still matter.
  if(d.byteLength<expected||d.byteLength>256) throw new Error(`响应长度 ${d.byteLength}，至少应为 ${expected}`);
  if (d.getUint8(0) !== id) throw new Error("响应 report ID 不匹配");
  return new DataView(d.buffer, d.byteOffset+1, reports[id]);
}
export function text(d, offset, size) {
  const bytes = new Uint8Array(d.buffer,d.byteOffset+offset,size);
  const end = bytes.indexOf(0);
  return new TextDecoder().decode(end<0 ? bytes : bytes.subarray(0,end));
}
export function address(d, offset) {
  return Array.from({length:6},(_,i)=>d.getUint8(offset+i).toString(16).padStart(2,"0")).join(":");
}
export function status(data) {
  const d=view(data,40), f=d.getUint8(1), us=d.getUint8(9);
  const usbFormat=d.getUint32(12,true);
  return {connected:!!(f&1),streaming:!!(f&2),connecting:!!(f&4),scanning:!!(f&32),
    slot:d.getUint8(3),codec:d.getUint8(7),boot:!!(us&1),uac:us&4?1:2,
    usbRate:usbFormat&0xfffff,usbBits:usbFormat>>>20,
    mode:d.getUint8(10),volume:d.getUint8(11),button:d.getUint8(18),
    disabled:d.getUint8(30),peer:address(d,32)};
}
export function detail(data) {
  const d=view(data,64);
  if(d.getUint8(0)!==1) throw new Error("不兼容的 AC792 扩展版本");
  const lhdcRate=d.getUint8(62);
  const lhdcMaxRate=d.getUint8(63);
  return {result:d.getUint8(1),op:d.getUint8(2),preference:d.getUint8(3),supported:d.getUint8(4),
    disabled:d.getUint8(5),actual:d.getUint8(6),flags:d.getUint8(7),rate:d.getUint32(8,true),
    bits:d.getUint8(6) ? (d.getUint8(7)&128 ? 24 : 16) : 0,
    bitrate:d.getUint32(12,true),generation:d.getUint32(16,true),packets:d.getUint32(20,true),
    busy:d.getUint32(24,true),overflow:d.getUint32(28,true),revision:d.getUint32(32,true),
    saved:d.getUint32(36,true),token:d.getUint16(40,true),queued:d.getUint8(42),fallback:!!d.getUint8(43),
    nativeResult:d.getInt32(44,true),channels:d.getUint16(48,true),mode:d.getUint8(50),
    bitpool:d.getUint8(51),nchannels:d.getUint8(52),blocks:d.getUint8(53),subbands:d.getUint8(54),
    allocation:d.getUint8(55),frameSamples:d.getUint16(56,true),negotiationPreference:d.getUint8(58),
    timeout:!!d.getUint8(59),attempts:d.getUint8(60),encrypted:!!d.getUint8(61),
    lhdcRate:lhdcRates[lhdcRate]?lhdcRate:0,
    lhdcMaxRate:lhdcRates[lhdcRate] ? (lhdcRates[lhdcMaxRate] ? lhdcMaxRate : 2) : 0};
}
export function codecParameters(detail) {
  const {actual, mode, bitpool, blocks, subbands, frameSamples}=detail;
  if(!actual||!frameSamples) return "";
  const frame=`samples/frame=${frameSamples}`;
  return actual===1?`SBC mode=${mode} bitpool=${bitpool} blocks=${blocks} subbands=${subbands} ${frame}`:frame;
}
export function slots(data) {
  const d=view(data,80);
  return Array.from({length:2},(_,i)=>{const o=1+i*39;return {slot:i+1,valid:d.getUint8(o)===1,
    address:address(d,o+1),name:text(d,o+7,32)}});
}
export function scan(data) {
  const d=view(data,126), n=d.getUint8(0);
  if(n>4) throw new Error("扫描结果数量非法");
  return Array.from({length:n},(_,i)=>{const o=1+i*31;return {index:i,address:address(d,o),
    rssi:d.getInt8(o+6),name:text(d,o+7,24)}});
}
export function hidTransport(device) {
  return {raw:device, async open(){if(!device.opened) await device.open()},
    async get(id){return hidPayload(id, await device.receiveFeatureReport(id))},
    async set(data){await device.sendFeatureReport(2,data)},
    async close(){if(device.opened) await device.close()}};
}
export function usbTransport(device) {
  let itf;
  return {raw:device, async open(){
    if(!device.opened) await device.open();
    if(!device.configuration) await device.selectConfiguration(1);
    const found=device.configuration.interfaces.find(i=>i.alternates.some(a=>a.interfaceClass===255&&a.endpoints.length===0));
    if(!found) throw new Error("找不到 WebUSB 配置接口");
    itf=found.interfaceNumber; await device.claimInterface(itf);
  }, async get(id){
    const r=await device.controlTransferIn({requestType:"vendor",recipient:"interface",request:16,value:id,index:itf},reports[id]);
    if(r.status!=="ok"||!r.data) throw new Error("WebUSB 读取失败："+r.status);
    return view(r.data,reports[id]);
  },async set(data){
    const r=await device.controlTransferOut({requestType:"vendor",recipient:"interface",request:17,value:2,index:itf},data);
    if(r.status!=="ok") throw new Error("WebUSB 写入失败："+r.status);
  },async close(){try{if(itf!==undefined) await device.releaseInterface(itf)}finally{if(device.opened)await device.close()}}};
}
