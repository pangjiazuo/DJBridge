# 把 iPhone 绑定到 DJBridge

先在 iPhone 上安装自己签名的 DJBridge。建议用 Xcode 运行到真机，确保 Mac 能启动 App 并访问它的文件。请用原生 USB Serial/JTAG 接口连接 ESP32-C3，外置 USB 转串口芯片不适用。

1. Mac 上装好 Xcode 和 Python 3。用数据线接上小板和 iPhone，解锁手机，按提示信任 Mac 并打开开发者模式。只接一块小板。退出占用串口的软件。
2. 在这个目录打开终端。如果还没装 pyserial，先执行下面两行。

   ```sh
   python3 -m venv .venv
   .venv/bin/python -m pip install pyserial
   ```

3. 执行 `.venv/bin/python pair.py`。如果已有安装 pyserial 的 Python 环境，也可以直接用 `python3 pair.py`。脚本会启动 App，在手机和小板间交换公钥。看到「已绑定」后，保持小板供电，用手机蓝牙连接。
4. 如果自己签名时改过 Bundle ID，运行时加上 `--bundle` 和实际值。例如 `.venv/bin/python pair.py --bundle com.example.mybridge`。默认值是 `org.djbridge.mobile`。

只检查板子是否能识别，可加 `--check`。如果已经绑过另一部手机，请先确认是否需要换机。**清除旧配对会同时删除板上的授权、任务和历史，无法恢复。** 正常升级不需要清除配对。
