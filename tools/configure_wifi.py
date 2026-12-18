"""Set Wi-Fi over the native USB debug port without putting secrets in shell history."""
import getpass
import json
import time

import serial
from serial.tools import list_ports


def main():
    ports = [p.device for p in list_ports.comports() if (p.vid, p.pid) == (0x303A, 0x1001)]
    if len(ports) != 1:
        raise SystemExit("请只连接一块 ESP32-S3 的原生 USB 口。")
    with serial.Serial(ports[0], 115200, timeout=0.5) as board:
        board.write(b"v")
        deadline = time.monotonic() + 5
        while not board.readline().startswith(b"[status] fw="):
            if time.monotonic() > deadline:
                raise SystemExit("未检测到支持 USB 配网的固件。")
            board.write(b"v")
        ssid = input("2.4 GHz Wi-Fi 名称：")
        password = getpass.getpass("Wi-Fi 密码（输入时隐藏）：")
        if not 1 <= len(ssid.encode()) <= 32 or len(password.encode()) > 64:
            raise SystemExit("网络名称或密码长度无效。")
        payload = json.dumps({"ssid": ssid, "pass": password}, ensure_ascii=False)
        board.write(payload.encode() + b"\n")
        deadline = time.monotonic() + 45
        accepted = False
        while time.monotonic() < deadline:
            line = board.readline()
            if b"[setup] rejected" in line:
                raise SystemExit("设备未能保存配置。")
            if b"[setup] accepted" in line:
                accepted = True
            if accepted and b"[net] wifi ok" in line:
                print("已连接 Wi-Fi。")
                return
        raise SystemExit("尚未连接，请核对网络名称和密码后重试。")


if __name__ == "__main__":
    main()
