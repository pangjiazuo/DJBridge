# 自己编译 DJBridge

以下命令都从仓库根目录开始。手机端版本为 1.10.0（14），ESP32-C3 固件为 1.1。发布版的应用标识是 `org.djbridge.mobile`。使用不同标识或签名安装的旧版可能无法沿用原来的手机身份，请勿直接删除旧版。

## Android

用 Android Studio 打开 `Android_PRJ/DJBridge`，安装 SDK 36 和 Build Tools 36.0.0。命令行构建时让 JAVA_HOME 指向 Android Studio 自带的 JDK，ANDROID_HOME 指向 Android SDK。

```sh
cd Android_PRJ/DJBridge
./gradlew testDebugUnitTest assembleDebug assembleRelease
```

调试版可从 `app/build/outputs/apk/debug/` 取出。Release 包在 `app/build/outputs/apk/release/`，用自己的发布密钥签名后再安装。仓库不含签名密钥。项目默认启用国内 Maven 镜像，可在 gradle.properties 删除 `useChinaMirror=true`。

## iOS

在 Mac 上使用 Xcode，本次构建使用 Xcode 27.3。先下载并校验 [BeeWare 的 Python 3.13 iOS 运行库](https://github.com/beeware/Python-Apple-support/releases/tag/3.13-b20)。

```sh
cd iOS_PRJ/DJBridge
./setup-python.sh
open DJBridge.xcodeproj
```

在 Signing & Capabilities 里选自己的开发团队，必要时设置唯一的 Bundle ID，选择 iPhone 运行。安装后在 App 首页搜索小板，点「绑定」。使用 Release 中的 IPA 时，需要对 App 及内嵌框架重签名。

账号模块的离线测试可执行 `python3 -B Tests/AccountCheck.py` 和 `python3 -B Tests/BridgeCheck.py`。后者需要 Swift 编译器。账号模块参考 [ha-dji-power-ble](https://github.com/zuyan9/ha-dji-power-ble)，许可见 [iOS](iOS_PRJ/DJBridge/Account/LICENSE.upstream) 和 [Android](Android_PRJ/DJBridge/LICENSE.upstream)。

## ESP32-C3

先激活 ESP-IDF 6.1.1 环境。

```sh
cd ESP32_PRJ/DJBridge
idf.py -D IDF_TARGET=esp32c3 build
cd build
python -m esptool --chip esp32c3 merge-bin -o DJBridge-full.bin @flash_args
```

`DJBridge-full.bin` 从 0x0000 写入，内含引导程序、0x8000 的分区表和 0x10000 的应用。只更新相同分区布局的板子时，使用 `DJBridge.bin` 写到 0x10000。绑定和任务保存在 0x380000 开始的 NVS 分区。不要整片擦除。

在固件工程目录运行 `bash tests/run.sh` 和 `bash tests/host/test_clock.sh` 可做不连接硬件的测试。

## 蓝牙绑定测试

Android 的 `testDebugUnitTest` 和 iOS 的 `Tests/ChannelCheck.swift` 覆盖绑定消息和首条加密命令。固件的 `tests/host/run.sh` 使用临时身份和内存存储测试首次绑定、超时、信号门槛、重连和换机。在已安装 Swift 的 macOS 上还会运行 iOS 与固件之间的互通测试。

在固件目录下执行以下命令。需要 CMake、主机 C 编译器和安装了 jsonschema、jinja2 的 Python 环境。

```sh
export PSA_SOURCE="$IDF_PATH/components/mbedtls/mbedtls/tf-psa-crypto"
export PSA_BUILD="$PWD/build-host"
cmake -S "$PSA_SOURCE" -B "$PSA_BUILD" -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DCMAKE_C_FLAGS="-I$PWD/tests/host" -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build "$PSA_BUILD" --target tfpsacrypto
bash tests/host/run.sh
```
