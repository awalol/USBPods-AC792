import {VID,PID,LHDC_RATE_OP,lhdcRates,codecNames,reasons,results,command,status,detail,codecParameters,slots,scan,text,hidTransport,usbTransport} from "./protocol.mjs";
const $=id=>document.getElementById(id), wait=ms=>new Promise(r=>setTimeout(r,ms));
let transport, token=0, sessionTag=0, session=0, codecMask=-1, polling=false, failures=0, chain=Promise.resolve(), busy=false;
let lhdcMaxRate=-1;
let attaching=false, reconnecting=false, autoConnect=true, preferredTransport=navigator.hid?"hid":"usb";
const message=value=>{$("message").textContent=value};
const matches=d=>d.vendorId===VID&&d.productId===PID;
function controls() {
  document.querySelectorAll("#device button,#device select,#device input").forEach(e=>e.disabled=busy||!transport);
  if(transport) {
    $("boot").disabled=busy||$("mode").value==="3";
    $("lhdc-rate").disabled=busy||$("lhdc-rate-row").hidden;
  }
}
function detached() {
  session++;transport=null;chain=Promise.resolve();busy=false;failures=0;
  codecMask=-1;lhdcMaxRate=-1;$("found").replaceChildren();$("slots").replaceChildren();
  $("device").hidden=true;$("close").disabled=true;
  $("open-hid").disabled=!navigator.hid;$("open-usb").disabled=!navigator.usb;
}
async function attach(next,silent=false) {
  if(transport||attaching) return;
  attaching=true;$("open-hid").disabled=$("open-usb").disabled=true;
  try {
    await next.open();
    const caps=await next.get(12);
    if(caps.getUint8(0)!==1||caps.getUint8(2)!==3) throw new Error("设备未提供 AC792 配置协议");
    detail(await next.get(13));status(await next.get(3));
    transport=next;session++;failures=0;
    const seeds=crypto.getRandomValues(new Uint16Array(2));token=seeds[0];sessionTag=seeds[1];
    const generation=session;
    const v=await next.get(4);$("version").textContent=`固件 ${text(v,2,14)} · protocol ${v.getUint16(0,true)}`;
    if(generation!==session) return;
    $("device").hidden=false;$("close").disabled=false;
    $("open-hid").disabled=$("open-usb").disabled=true;
    message("配置接口已连接");await poll();
  }catch(e){await next.close().catch(()=>{});if(!silent)message(e.message);detached()}
  finally{attaching=false;if(!transport){$("open-hid").disabled=!navigator.hid;$("open-usb").disabled=!navigator.usb}}
}
async function reconnect() {
  if(!autoConnect||transport||attaching||reconnecting) return;
  reconnecting=true;
  try{
    const api=preferredTransport==="hid"?navigator.hid:navigator.usb;
    if(!api) return;
    const candidates=(await api.getDevices()).filter(matches).reverse();
    for(const raw of candidates){
      if(!autoConnect||transport)break;
      await attach(preferredTransport==="hid"?hidTransport(raw):usbTransport(raw),true);
    }
  }catch(e){/* A stale grant is retried; no permission picker is opened here. */}
  finally{reconnecting=false}
}
async function transact(op,value=0,extra=0,save=false) {
  const owner=transport, generation=session;
  if(!owner) throw new Error("配置设备已断开");
  token=(token%65535)+1;
  const request=command(op,value,extra,token,sessionTag), expected=token;
  await owner.set(request);
  const deadline=Date.now()+3500;
  let result;
  while(Date.now()<deadline) {
    if(session!==generation||transport!==owner) {
      if(op===7) return {submitted:true}; // SET completed before the expected reboot
      throw new Error("请求期间设备已断开");
    }
    try{result=detail(await owner.get(13))}
    catch(e){if(op===7)return{submitted:true};throw e}
    if(result.token===expected&&result.op===op&&result.result!==1) {
      if(result.result!==0) throw new Error(`${results[result.result]||"未知错误"} · command ${op}`);
      if(!save||result.revision===result.saved) return result;
    }
    await wait(60);
  }
  throw new Error(save?"保存尚未完成，请查看设备日志":"请求超时，请检查蓝牙日志");
}
function send(op,value=0,extra=0,save=false) {
  const generation=session;
  const job=chain.catch(()=>{}).then(async()=>{
    if(session!==generation) throw new Error("设备连接已更换");
    busy=true;controls();
    try {const r=await transact(op,value,extra,save);message(save?"设置已保存到设备":op===7?"升级请求已提交":`命令 ${op} 已执行`);return r}
    finally{if(generation===session){busy=false;controls();await poll()}}
  });
  chain=job;
  job.catch(e=>{if(generation===session)message(e.message)});
  return job;
}
function button(label,fn) {
  const e=document.createElement("button");e.textContent=label;e.onclick=()=>fn().catch(()=>{});e.disabled=busy;return e;
}
async function poll() {
  if(!transport||polling) return;
  polling=true;const owner=transport,generation=session;
  try {
    const d=status(await owner.get(3)), x=detail(await owner.get(13));
    const saved=slots(await owner.get(5)), found=scan(await owner.get(6));
    if(generation!==session) return;
    failures=0;
    const peer=saved.find(s=>s.valid&&s.address===d.peer);
    const params=codecParameters(x);
    $("live").textContent=`${!(x.flags&64)?"蓝牙未就绪":d.connected?"耳机已连接":x.timeout?"A2DP 协商超时":d.connecting?"正在连接":d.scanning?"正在扫描":x.flags&1?"等待 A2DP 协商":"耳机未连接"} · ${peer?.name||d.peer}\n`
      +`实际：${x.actual?`${codecNames[x.actual]} · ${x.rate} Hz · ${x.bits} 位 · ${x.nchannels} 声道 · ${Math.round(x.bitrate/1000)} kbps`:"尚未协商"}\n`
      +(params?`${params}\n`:"")
      +`UAC${d.uac}${d.usbRate?` · ${d.usbRate} Hz · ${d.usbBits} 位`:""} · channels=0x${x.channels.toString(16)} · ${d.streaming?"播放中":"未播放"} · generation=${x.generation}\n`
      +`发送包=${x.packets} 阻塞=${x.busy} 溢出字节=${x.overflow} SDK 返回=${x.nativeResult} A2DP 请求次数=${x.attempts}`;
    for(const [id,value]of[["slot",d.slot],["mode",d.mode],["volume",d.volume],["button-mode",d.button]]) {
      if(document.activeElement!==$(id)&&!busy) $(id).value=value;
    }
    if(!busy) $("boot").checked=d.boot;
    $("volume-value").textContent=d.volume;
    $("saved").textContent=x.saved===x.revision?"已保存":`等待保存 · ${x.saved}/${x.revision}`;
    $("slots").replaceChildren();
    saved.forEach(s=>{
      const row=document.createElement("p");row.textContent=`槽 ${s.slot} · ${s.valid?s.name||s.address:"空"} `;
      row.append(button("连接",()=>send(3,s.slot)),button("清除此槽",()=>send(14,s.slot)));$("slots").append(row);
    });
    $("found").replaceChildren();
    found.forEach(s=>{
      const row=document.createElement("p");row.textContent=`${s.name||s.address} · ${s.rssi} dBm `;
      row.append(button("配对到默认槽",()=>send(15,s.index)));$("found").append(row);
    });
    if(codecMask!==x.supported){
      codecMask=x.supported;
      $("codec").replaceChildren(new Option("自动 · SBC 回退","0"));
      $("codecs").replaceChildren();
      for(let id=1;id<=5;id++){
        const supported=!!(x.supported&(1<<id));
        const option=new Option(codecNames[id],id);option.disabled=!supported;$("codec").add(option);
        const row=document.createElement("tr");
        const detail=supported?"按最终协商参数编码":reasons[id];
        for(const value of[codecNames[id],supported?"支持":"不可用",detail]){
          const cell=document.createElement("td");cell.textContent=value;row.append(cell);
        }
        $("codecs").append(row);
      }
    }
    if(!busy&&document.activeElement!==$("codec"))$("codec").value=x.preference;
    if(lhdcMaxRate!==x.lhdcMaxRate) {
      lhdcMaxRate=x.lhdcMaxRate;
      const options=Object.entries(lhdcRates).filter(([id])=>Number(id)<=lhdcMaxRate)
        .map(([id,kbps])=>new Option(`${kbps} kbps${id==="1"?"（默认）":""}`,id));
      $("lhdc-rate").replaceChildren(...options);
      $("lhdc-rate").value=x.lhdcRate;
    }
    if(!busy&&document.activeElement!==$("lhdc-rate"))$("lhdc-rate").value=x.lhdcRate;
    $("lhdc-rate-row").hidden=!(x.supported&(1<<5))||!x.lhdcRate;
    $("preference").textContent=`保存偏好：${codecNames[x.preference]}；本次协商偏好：${codecNames[x.negotiationPreference]}；实际：${x.actual?codecNames[x.actual]:"尚未协商"}`
      +(x.lhdcRate?`；已设 LHDC 目标：${lhdcRates[x.lhdcRate]} kbps`:"")
      +(x.fallback?`；回退原因：${x.supported&(1<<x.negotiationPreference)?"耳机未协商所选编码":reasons[x.negotiationPreference]}`:"")
      +(x.preference!==x.negotiationPreference?"；新偏好在下次连接生效":"");
    controls();
  }catch(e){
    if(generation===session&&++failures>=3){detached();message(`配置连接失效：${e.message}。可重新连接。`)}
  }finally{polling=false}
}
$("open-hid").onclick=async()=>{autoConnect=false;try{
  const [d]=await navigator.hid.requestDevice({filters:[{vendorId:VID,productId:PID,usagePage:0xff00}]});
  if(d){preferredTransport="hid";autoConnect=true;await attach(hidTransport(d))}
}catch(e){message(e.message)}};
$("open-usb").onclick=async()=>{autoConnect=false;try{
  const d=await navigator.usb.requestDevice({filters:[{vendorId:VID,productId:PID}]});
  if(d){preferredTransport="usb";autoConnect=true;await attach(usbTransport(d))}
}catch(e){message(e.message)}};
$("close").onclick=async()=>{autoConnect=false;const d=transport;detached();await d?.close().catch(()=>{});message("已关闭配置连接")};
document.querySelectorAll("[data-op]").forEach(e=>e.onclick=()=>send(+e.dataset.op,+(e.dataset.value||0)).catch(()=>{}));
$("scan").onclick=()=>{$("found").replaceChildren();send(16).catch(()=>{})};
$("slot").onchange=()=>send(12,+$("slot").value).catch(()=>{});
$("codec").onchange=()=>send(49,+$("codec").value).catch(()=>{});
$("lhdc-rate").onchange=()=>send(LHDC_RATE_OP,+$("lhdc-rate").value,0,true)
  .catch(()=>{$("lhdc-rate").blur();poll()});
$("boot").onchange=()=>send(24,1,$("boot").checked?1:0).catch(()=>{});
$("mode").onchange=()=>send(25,+$("mode").value).catch(()=>{});
$("volume").oninput=()=>{$("volume-value").textContent=$("volume").value};
$("volume").onchange=()=>send(26,+$("volume").value).catch(()=>{});
$("button-mode").onchange=()=>send(37,+$("button-mode").value).catch(()=>{});
$("save").onclick=()=>send(50,0,0,true).catch(()=>{});
$("update").onclick=async()=>{if(!confirm("进入下载模式并停止音频？"))return;
  try{
    await send(50,0,0,true);
    await send(7);message("升级请求已提交，请确认设备进入下载模式并运行页面显示的下载命令");
  }catch(e){message(e.message)}
};
for(const api of[navigator.hid,navigator.usb].filter(Boolean))api.addEventListener("disconnect",e=>{
  if(transport?.raw===e.device){detached();message("USBPods 已拔出")}
});
setInterval(()=>poll(),1000);
setInterval(()=>reconnect(),2000);
detached();
message(navigator.hid||navigator.usb
  ?"请连接 USBPods，并允许浏览器访问配置接口。"
  :"当前页面无法访问 WebHID 或 WebUSB。请用 Chrome 或 Edge 从 localhost 或 HTTPS 打开。");
reconnect();
