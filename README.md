# Passport-Glance

**轻轻一瞥，消息可见。** Passport-Glance 是为 FoloToy AI Passport 制作的独立固件，把设备变成 iPhone 的随身通知屏。通过蓝牙直连，不需要安装配套 App，也不依赖 Wi‑Fi 或云服务。

## 界面预览

| 通知预览 | 通知详情 | iPhone 来电 |
| :---: | :---: | :---: |
| <img src="docs/assets/passport-glance/notification-preview.png" width="200" alt="首页显示通知来源、标题和正文"> | <img src="docs/assets/passport-glance/notification-detail.png" width="200" alt="通知详情和滚动提示"> | <img src="docs/assets/passport-glance/incoming-call.png" width="200" alt="来电界面显示本机静音与拒接操作"> |

| 工具箱 | 音乐控制 | 设置 |
| :---: | :---: | :---: |
| <img src="docs/assets/passport-glance/toolbox.png" width="200" alt="工具箱内的找手机、遥控拍照和音乐控制"> | <img src="docs/assets/passport-glance/music-control.png" width="200" alt="音乐页显示播放器、曲名、歌手和控制按键"> | <img src="docs/assets/passport-glance/settings.png" width="200" alt="设置页的提示音量、屏幕亮度和自动熄屏"> |

*以上为固件界面的 LVGL 渲染图，使用示例内容；并非实机照片。*

## 能做什么

- **看通知**：接收 iPhone 通过 Apple Notification Center Service（ANCS）共享的通知。支持简体中文预览、滚动查看详情和清除本机缓存。清除不会删除 iPhone 上的通知，iOS 重连时可能重新同步。
- **处理来电**：在铃响时全屏提示。短按 OK 只静音 Passport；仅在 iPhone 提供明确的拒接操作时，才显示长按下键拒接。Passport 不接听电话，也不传输通话音频。
- **iPhone 断连提醒**：蓝牙链路断开 3 秒后全屏提醒一次，按 OK 可关闭，重连后自动消失。使用「找手机」时不弹屏、不响，退出后也不补报这次断连。
- **找手机**：用已连接 iPhone 的蓝牙信号强弱和变化趋势判断是否走近。不能测量精确距离，也不会让手机响铃。
- **遥控拍照**：先在 iPhone 打开相机，再在拍照页按 OK 发送一次蓝牙音量加键。没有相机回执；未打开相机时，可能只会调高 iPhone 音量。如果快门始终未启用，可先在 iPhone 忽略设备，再从 Passport 的配对页确认重配。
- **控制音乐**：用上下键切歌、OK 播放或暂停、长按上下键调音量。曲名、歌手和可用操作由 iPhone 的 Apple Media Service（AMS）及当前播放器提供；不传音频或专辑封面。退出音乐页或熄屏后暂停曲目信息更新，回到音乐页再恢复。

## 开始使用

在 iPhone 的 **设置 → 蓝牙** 连接 **Passport-Glance**，确认配对后允许共享系统通知。已有配对时，Passport 重启或从已加密连接断开后会立刻发可连接广播，前 30 秒用较短的广播间隔，之后回到省电间隔。蓝牙连接由 iPhone 发起；连接后还要等通知服务就绪。如果已连接但没有通知，请检查该蓝牙设备的共享系统通知权限，以及对应 App 的通知预览设置。iPhone 未共享的标题或正文不会显示。

| 位置 | 操作 |
| --- | --- |
| 首页 | 上／下循环浏览，短按 OK 打开详情；若通知自动亮屏后隐藏了正文，首次短按 OK 只在首页显示该条标题和正文，再按才打开详情。亮屏停留在首页时，新通知到达会自动切到该条 |
| 首页长按 | **上**：清除本机通知（需确认） · **OK**：设置 · **下**：工具箱 |
| 通知详情 | 上／下滚动，长按 OK 返回 |
| 设置 | 上／下选项目，短按 OK 循环切换并保存；长按 OK 返回。进入「关于」可查看当前固件版本 |
| 工具箱 | 上／下选工具，OK 打开；工具页长按 OK 返回工具箱 |

iPhone 标为静默的通知仍会进入列表；如果已亮屏且正在浏览首页，会显示该条，但它本身不触发响铃或自动亮屏。

默认保留 20 条通知、开启「静音模式」、20 秒自动熄屏。通知自动亮屏时默认隐藏标题和正文；如果想直接看到内容，请关闭「亮屏隐藏正文」，并将「首页预览」设为「完整」。可调三档提示音量、四档屏幕亮度。通知铃声有「松木」「木语」「微光」三款。关闭「静音模式」后，切换铃声或调整提示音量会自动试听当前铃声；开启「静音模式」时，这两项会变灰并跳过，已选设置不会丢失。

「断连提醒」默认开启，「断连提示音」默认关闭。开启「静音模式」或关闭「断连提醒」后，「断连提示音」会变灰并跳过，不清除之前的选择。静音不影响断连全屏提示，专属断连音沿用「提示音量」。

通知只缓存在内存，断开连接时清空；设置和蓝牙配对记录保存在本机 NVS。正文中的 emoji 会过滤，未收录的字符用 `□` 显示。右上角显示本机电量，并在 20% 和 10% 低电量档位提示；iPhone 是否在「电池」小组件中显示 Passport 由 iOS 决定。

## 待机与续航

自动熄屏前 3 秒调暗背光，按键可恢复亮度并重新计时。熄屏时暂停界面刷新和非必要的信号读取，尽量维持蓝牙连接，以继续接收通知和来电。实际续航随设备、电池状态、亮屏时间和蓝牙连接参数变化。

## 从源码构建

适用于 FoloToy AI Passport（ESP32-C3、8 MB Flash、无 PSRAM、240×320 屏幕）。使用 **ESP-IDF 5.5.3**；首次安装请参考[环境配置](docs/development/engineering/environment-setup.zh_CN.md)。

```bash
git clone --branch feature/passport-glance https://github.com/MingoZacwu/Passport-Glance.git
cd Passport-Glance
source "$HOME/esp/esp-idf-v5.5.3/export.sh"  # 如安装在其他路径，请替换
idf.py --version
./tools/validate.sh                         # 静态检查、主机测试、固件构建和镜像校验
```

构建完成后，完整镜像为 `build/Passport-Glance-full.bin`，对应的 ELF、MAP 与分段镜像在 `build/firmware/<sha256>/`。仓库根目录的 [`version.txt`](version.txt) 决定镜像内嵌版本，设备可在「设置 → 关于」查看。发布记录见[变更日志](docs/CHANGELOG.zh_CN.md)。从 `0x0` 写入完整镜像可能重置 NVS（设置和配对）；如需保留，请按[烧录与已存数据](docs/development/engineering/firmware-layout.zh_CN.md#烧录与已存数据)使用兼容的分段刷写方式。

## 致谢与许可

项目基于 [FoloToy AI Passport](https://github.com/FoloToy/ai-passport) 的板级支持，项目代码使用 [MIT 许可证](LICENSE)。中文字体为 [Noto Sans SC](https://github.com/google/fonts/tree/main/ofl/notosanssc) 的 17 px、Medium（500）、4 bpp 压缩子集，涵盖 GB2312 的全部 6,763 个汉字，并额外收录部分姓名用字、标点及界面字符，按 [SIL OFL](assets/fonts/OFL-NotoSansSC.txt) 分发。固定大字和图标取自 [Montserrat](assets/fonts/OFL-Montserrat.txt) 与 [Font Awesome 5](assets/fonts/LICENSE-FontAwesome5.txt)。emoji 分类数据取自 [Unicode 17.0](https://www.unicode.org/Public/17.0.0/ucd/emoji/emoji-data.txt)，采用 [Unicode License V3](assets/UNICODE-LICENSE.txt)。

日常构建不需要重新生成字型。维护时使用 `python3 tools/generate_glance_font.py /path/to/NotoSansSC.ttf`（FontTools 4.61.1、`lv_font_conv` 1.5.3），以及在安装锁定的 LVGL 依赖后运行 `python3 tools/generate_glance_display_fonts.py`。当前 Noto Sans SC 源文件 SHA-256 为 `a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da`。
