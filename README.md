# DJBridge

用一块 ESP32-C3 小板，把手机和 DJI 户外电源连起来。打开 App 就能看电量、看功率、开关支持的端口。比如想让 USB 口每晚 11 点关闭，把任务存到板子里就行。只要板子有电、能连上电源，手机离开也能执行。

**[下载 App、固件和 iPhone 绑定工具](https://github.com/pangjiazuo/DJBridge/releases/latest)**

## 先给小板刷固件

准备一块 **ESP32-C3，4 MB 闪存，带原生 USB 接口** 的开发板和一根能传数据的 USB 线。固件只刷到小板上，别刷到 DJI 电源上。

打开乐鑫 Flash Download Tool，芯片选 ESP32-C3，模式选 DIO，频率选 80 MHz，容量选 4 MB。下面两行**只选一行**，勾选文件，填好地址，选对串口后点 START。完成后重启小板。

| 你的情况 | 下载哪个文件 | 烧录地址 |
| --- | --- | --- |
| 第一次刷 DJBridge | 文件名带 `full` 的 BIN，含引导程序、分区表和应用 | `0x0000` |
| 已刷过 DJBridge，分区表与本项目一致 | 文件名带 `app` 的 BIN，只更新应用 | `0x10000` |

**升级别点 ERASE。** 整片擦除会丢失手机绑定、电源授权和自动化任务。

## 再把手机连上

- **安卓 10 及以上**　安装 APK。用 USB 数据线把板子直连支持 OTG 的手机，点首页「绑定手机」，允许 USB 访问。
- **iPhone，iOS 17 及以上**　IPA 未签名，需要自己签名安装。首次绑定要用装有 Xcode 的 Mac，同时连接 iPhone 和小板，运行 [绑定工具](ESP32_PRJ/DJBridge/Service)。推荐直接用 Xcode 安装，方便首次绑定。

绑定后给板子持续供电，打开手机蓝牙，在 App 里连接 `DJBridge-xxxx`。先断开 DJI Home 对电源的蓝牙连接，再选择自己的电源，按提示授权。授权后就可以查看电量、开关端口和设置自动化了。

一块板只绑一部手机。换手机、换应用标识或重装前，请保留原来的 App 和绑定。**清除旧配对也会删除板上的电源授权、任务和历史。** 板子彻底断电后，定时任务需要用手机或 2.4 GHz Wi-Fi 重新校时。

## 可以用哪些电源

主要适配 Power 1000 Mini。Power 1000 V2、Power 2000、Power Auro 2000 Elite 也有对应代码，尚未逐台实测。初代 Power 1000 仅能识别。可控制的端口以设备实际返回为准。

这是非官方项目。账号功能参考 [ha-dji-power-ble](https://github.com/zuyan9/ha-dji-power-ble)。请只连接自己的设备，别把密码、验证码或设备凭据贴到 Issues 里。

[安卓源码](Android_PRJ/DJBridge) · [iOS 源码](iOS_PRJ/DJBridge) · [固件源码](ESP32_PRJ/DJBridge) · [编译说明](BUILD.md)
