"""One-time local enrollment. Only P-256 public keys are transferred via USB/Xcode."""
from pathlib import Path
import argparse
import base64
import json
import re
import subprocess
import tempfile
import time
import serial
from serial.tools.list_ports import comports

BUNDLE = "org.djbridge.mobile"
DEV = ["xcrun", "devicectl"]

def phone_id():
    result = subprocess.run(DEV+["list","devices","--json-output","-"],capture_output=True,check=True)
    matches=[]
    for item in json.loads(result.stdout)["result"]["devices"]:
        hw=item.get("hardwareProperties",{})
        if hw.get("deviceType")=="iPhone" and hw.get("reality")=="physical" and item["connectionProperties"].get("pairingState")=="paired":
            matches.append(hw["udid"])
    if len(matches)!=1:
        raise SystemExit("请选择一台已信任的 iPhone，或在命令行用 --device 指定。")
    return matches[0]

def run(uid,*args):
    subprocess.run(DEV+["device",*args,"--device",uid,"--timeout","25","--quiet"],check=True)

def start(uid,bundle,setup=False):
    cmd=DEV+["device","process","launch","--terminate-existing","--device",uid,
             "--timeout","25","--quiet",bundle]
    if setup:cmd.append("--pb-register")
    subprocess.run(cmd,check=True)

def ask(s,cmd,prefix):
    s.write((cmd+"\n").encode("ascii"))
    end=time.monotonic()+4
    while time.monotonic()<end:
        value=s.readline().decode("ascii","ignore").strip()
        if value.startswith("MINI "+prefix):
            return value[5:]
        if value=="MINI REJECTED":
            raise SystemExit("DJBridge 已绑定其他手机。需要换机时请先清除旧绑定。")
    raise SystemExit("请确认固件版本和 USB 连接。")

def check(s):
    for _ in range(5):
        try:
            info = ask(s,"diag","BRIDGE v")
            if info.startswith(("BRIDGE v2 ", "BRIDGE v3 ", "BRIDGE v4 ", "BRIDGE v5 ", "BRIDGE v5.1 ", "BRIDGE v6 ", "BRIDGE v7 ", "BRIDGE v8 ", "BRIDGE v1.0 ")):
                return info
        except SystemExit:
            continue
    raise SystemExit("找不到新版本 DJBridge 固件。")

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--bundle", default=BUNDLE, help="iPhone 上实际安装的 App 的 Bundle ID")
    parser.add_argument("--device")
    parser.add_argument("--check",action="store_true")
    parser.add_argument("--forget",action="store_true")
    parser.add_argument("--observe",action="store_true")
    options=parser.parse_args()
    domain = ["--domain-type", "appDataContainer", "--domain-identifier", options.bundle]
    found=[p for p in comports() if (p.vid,p.pid)==(0x303A,0x1001)]
    if len(found)!=1:raise SystemExit("请只连接一块 ESP32-C3 到 USB。")
    with serial.Serial(port=None,baudrate=115200,timeout=0.25,write_timeout=2,exclusive=True) as s:
        s.dtr=s.rts=False
        s.port=found[0].device
        s.open()
        time.sleep(.4)
        info=check(s)
        name=info.split()[2]
        if not re.fullmatch(r"(?:MiniBridge|DJBridge)-[0-9A-F]{4}",name):raise SystemExit("DJBridge 名称无效。")
        print(name,flush=True)
        if options.check:
            print(info)
            return
        if "phone=1" in info:
            raise SystemExit("请先在手机上断开连接。")
        if options.forget:
            if input("清除板上的手机绑定和所有电源授权？输入 FORGET 确认 > ")=="FORGET":
                ask(s,"forget-phone","FORGOTTEN")
                print("已清除。")
            return
        uid=options.device or phone_id()
        board=bytes.fromhex(ask(s,"identity","PUB ")[4:])
        if len(board)!=65 or board[0]!=4:raise SystemExit("DJBridge 身份无效。")
        with tempfile.TemporaryDirectory() as folder:
            phone=Path(folder)/"BridgePhone.pub"
            data=Path(folder)/"MiniBridge.pub"
            data.write_text(name+" "+base64.b64encode(board).decode("ascii"))
            start(uid,options.bundle,True)
            time.sleep(2)
            run(uid,"copy","from",*domain,"--source","Documents/BridgePhone.pub","--destination",str(phone))
            pub=phone.read_bytes()
            if len(pub)!=65 or pub[0]!=4:raise SystemExit("手机身份无效。")
            ask(s,"bind "+pub.hex(),"BOUND")
            run(uid,"copy","to",*domain,"--source",str(data),"--destination","Documents/MiniBridge.pub")
            verify=Path(folder)/"checked.pub"
            run(uid,"copy","from",*domain,"--source","Documents/MiniBridge.pub","--destination",str(verify))
            if data.read_bytes()!=verify.read_bytes():raise SystemExit("手机登记校验失败。")
            print("已绑定。请将 iPhone 靠近 DJBridge。",flush=True)
            start(uid,options.bundle)
            if options.observe:
                end=time.monotonic()+36
                while time.monotonic()<end:
                    line=s.readline().strip()
                    if line in (b"MINI PHONE LINK",b"MINI PHONE SECURE",b"MINI PHONE OFF",b"MINI PHONE AUTH FAILED"):
                        print(line.decode(),flush=True)
                    if line==b"MINI PHONE SECURE":
                        time.sleep(14)
                        break
                print(check(s),flush=True)

if __name__=="__main__":
    try: main()
    except (OSError,subprocess.CalledProcessError,ValueError,KeyError):
        raise SystemExit("请检查 USB 连接、iPhone 解锁状态和 DJBridge 安装情况。")
