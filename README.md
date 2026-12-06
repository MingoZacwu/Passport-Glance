# Passport-Glance

**轻轻一瞥，消息可见。** Passport-Glance 是为 FoloToy AI Passport 制作的独立固件，把设备变成 iPhone 的随身通知屏。通过蓝牙直连，不需要安装配套 App，也不依赖 Wi‑Fi 或云服务。

## 界面预览

| 通知预览 | 通知详情 | iPhone 来电 |
| :---: | :---: | :---: |
| <img src="docs/assets/passport-glance/notification-preview.png" width="200" alt="首页显示通知来源、标题和正文"> | <img src="docs/assets/passport-glance/notification-detail.png" width="200" alt="通知详情和滚动提示"> | <img src="docs/assets/passport-glance/incoming-call.png" width="200" alt="来电界面显示本机静音与拒接操作"> |

| 工具箱 | 音乐控制 |
| :---: | :---: |
| <img src="docs/assets/passport-glance/toolbox.png" width="200" alt="工具箱内的找手机、遥控拍照和音乐控制"> | <img src="docs/assets/passport-glance/music-control.png" width="200" alt="音乐页显示播放器、曲名、歌手和控制按键"> |

*以上为固件界面的 LVGL 渲染图，使用示例内容；并非实机照片。*

## 能做什么

- **看通知**：接收 iPhone 通过 Apple Notification Center Service（ANCS）共享的通知。支持简体中文预览、滚动查看详情和清除本机缓存。清除不会删除 iPhone 上的通知，iOS 重连时可能重新同步。
- **处理来电**：即使设备已上锁，也会全屏显示 iPhone 共享的来电人信息；非静音时播放「余晖」。短按 OK 只静音 Passport；仅在 iPhone 提供明确的拒接操作时，才显示长按下键拒接。Passport 不接听电话，也不传输通话音频。
- **iPhone 断连提醒**：蓝牙链路断开 3 秒后全屏提醒一次，按 OK 可关闭，重连后自动消失。使用「找手机」时不弹屏、不响，退出后也不补报这次断连。
- **找手机**：用已连接 iPhone 的蓝牙信号强弱和变化趋势判断是否走近。不能测量精确距离，也不会让手机响铃。
- **遥控拍照**：先在 iPhone 打开相机，再在拍照页按 OK 发送一次蓝牙音量加键。没有相机回执；未打开相机时，可能只会调高 iPhone 音量。如果快门始终未启用，可先在 iPhone 忽略设备，再从 Passport 的配对页确认重配。
- **控制音乐**：用上下键切歌、OK 播放或暂停、长按上下键调音量。曲名、歌手和可用操作由 iPhone 的 Apple Media Service（AMS）及当前播放器提供；不传音频或专辑封面。退出音乐页或熄屏后暂停曲目信息更新，回到音乐页再恢复。

## 开始使用

在 iPhone 的 **设置 → 蓝牙** 连接 **Passport-Glance**，确认配对后允许共享系统通知。已有配对时，Passport 重启或从已加密连接断开后会立刻发可连接广播，前 30 秒用较短的广播间隔，之后回到省电间隔。蓝牙连接由 iPhone 发起；连接后还要等通知服务就绪。如果已连接但没有通知，请检查该蓝牙设备的共享系统通知权限，以及对应 App 的通知预览设置。iPhone 未共享的标题或正文不会显示。

| 位置 | 操作 |
| --- | --- |
| 首页 | 上／下循环浏览，短按 OK 打开详情；若通知自动亮屏后隐藏了正文，首次短按 OK 只在首页显示该条标题和正文，再按才打开详情。亮屏停留在首页时，新通知到达会自动切到该条 |
| 首页长按 | **上**：清除本机通知（需确认） · **OK**：快捷控制 · **下**：工具箱 |
| 通知详情 | 上／下滚动，长按下键打开「通知规则」，长按 OK 返回 |
| 快捷控制 | 上／下按从左到右、从上到下的顺序循环选卡片（上键反向）；短按 OK 切换或执行。默认选中静音模式，按一次上键即选中「系统设置」。长按 OK 返回首页 |
| 系统设置 | 上／下选项目，短按 OK 打开子菜单或循环切换并保存；长按 OK 返回快捷控制的齿轮卡片。进入「关于」可查看当前固件版本 |
| 工具箱 | 上／下选工具，OK 打开；工具页长按 OK 返回工具箱 |

iPhone 标为静默或被 App／类别规则设为「静默通知」的通知仍会进入列表（除非被规则屏蔽），不会自动亮屏或响铃。只有命中 Passport 的静默规则，首页和详情才会在类别图标右下角显示灰色斜杠铃铛；同步历史或仅由 iPhone 标为静默的通知不会因此显示铃铛。

### 通知规则

在通知详情中长按下键，可同时调整该 App 和该通知所属类别的规则。上下键移动高亮，短按 OK 切换选中行的值，**长按 OK 才保存并返回**。从「系统设置 → 通知规则」也可以管理固定类别和已保存的 App 规则。

- **提醒并收录**：进入列表；是否自动亮屏或响铃仍取决于全局设置。
- **静默通知**：进入列表，但不自动亮屏或响铃。**屏蔽**：不收录，也不提醒。
- **App 规则优先于类别规则**。最多保存 16 条 App 例外，仅保存「静默通知」或「屏蔽」；切回「跟随类别」或在管理页删除规则都能释放名额。即使 App 未提供标识符，也能调整类别规则。
- **通知提醒 → 仅重要**：普通通知仍可收录，但只有带 iPhone 重要标记、且未被静默或屏蔽的通知可触发自动提醒。规则用于后续接收和同步，不主动回溯重建已缓存列表；响铃中的来电仍走独立的来电流程。

### 快捷控制与系统设置

快捷控制提供静音模式、手动锁定、屏幕亮度、提示音量、通知亮屏和系统设置。开启静音时，静音卡片使用红色图文和淡红底，选中时显示红色描边；未设置密码时「手动锁定」变灰并跳过。两层设置共用同一份偏好：选中音量（三档）或亮度（四档）后，短按 OK 原地切到下一档，最高档再按回到最低档。快捷控制用横向小格、系统设置列表用递增信号条显示档位，不另开页面。

默认保留 20 条通知、开启「静音模式」、20 秒自动熄屏。通知自动亮屏时默认隐藏标题和正文；如果想直接看到内容，请关闭「亮屏隐藏正文」，并将「首页预览」设为「完整」。通知铃声有「松木」「木语」「微光」三款。关闭「静音模式」后，切换铃声或调整提示音量会自动试听当前铃声；开启「静音模式」时，这两项会变灰并跳过，已选设置不会丢失。

「断连提醒」默认开启，「断连提示音」默认关闭。开启「静音模式」或关闭「断连提醒」后，「断连提示音」会变灰并跳过，不清除之前的选择。静音不影响断连全屏提示，专属断连音沿用「提示音量」。

通知只缓存在内存，断开连接时清空；设置和蓝牙配对记录保存在本机 NVS。正文中的 emoji 会过滤，未收录的字符用 `□` 显示。右上角显示本机电量：10–20% 显示红色单格，低于 10% 改为红框断开、中央白色叹号。全屏低电量提示仍在 20% 和 10% 两个档位触发；iPhone 是否在「电池」小组件中显示 Passport 由 iOS 决定。

### 按键密码与自动上锁

从「系统设置 → 安全」设置密码。短按上、下或 OK 共四次，可以重复同一键；再输入一次相同组合即可保存。启用密码后，每次开机都会上锁，也可以从「快捷控制 → 手动锁定」或「安全 → 立即上锁」手动上锁。主动唤醒时直接进入解锁页，唤醒设备的那一按不计入密码，长按 OK 清空本轮输入。更改或关闭密码需要验证原密码。

上锁时，符合「通知亮屏」和通知规则的提醒只显示来源 App，不显示发送人、标题或正文。按 OK 进入解锁页，输对后打开刚才的通知；通知已移除则回到首页。来电可直接显示和操作，结束后不会解除设备锁。

配对 iPhone 后，可选择「离手机自动上锁」：每次亮屏时检查一次已配对手机是否在附近，息屏时不做距离检查。开启后，可将「上锁距离」设为近、中或远（默认中）：近更早上锁，远允许更弱的信号。信号强弱会受墙体和人体遮挡影响，不对应固定米数。信号弱、断连或无法确认时，设备上锁：主动亮屏显示解锁页，合规的通知亮屏则只显示来源 App。手机重新靠近不会自动解锁；即使手机关机，也可用密码解锁。

此功能适合防止他人随手翻看，不是数据加密。连续输错 5 次后须等待 30 秒，后续再输错会延长等待，重启不会跳过限制。忘记密码无法找回；清除 NVS 会同时清除本机设置和蓝牙配对记录。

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

构建完成后，完整镜像为 `build/Passport-Glance-full.bin`，对应的 ELF、MAP 与分段镜像在 `build/firmware/<sha256>/`。仓库根目录的 [`version.txt`](version.txt) 决定镜像内嵌版本，设备可在「系统设置 → 关于」查看。发布记录见[变更日志](docs/CHANGELOG.zh_CN.md)。从 `0x0` 写入完整镜像可能重置 NVS（设置和配对）；如需保留，请按[烧录与已存数据](docs/development/engineering/firmware-layout.zh_CN.md#烧录与已存数据)使用兼容的分段刷写方式。

## 致谢与许可

项目基于 [FoloToy AI Passport](https://github.com/FoloToy/ai-passport) 的板级支持，项目代码使用 [MIT 许可证](LICENSE)。中文字体为 [Noto Sans SC](https://github.com/google/fonts/tree/main/ofl/notosanssc) 的 17 px、Medium（500）、4 bpp 压缩子集，涵盖 GB2312 的全部 6,763 个汉字，并额外收录部分姓名用字、标点及界面字符，按 [SIL OFL](assets/fonts/OFL-NotoSansSC.txt) 分发。固定大字和图标取自 [Montserrat](assets/fonts/OFL-Montserrat.txt) 与 [Font Awesome 5](assets/fonts/LICENSE-FontAwesome5.txt)。安全页的小字号提示使用 [Source Han Sans SC](assets/fonts/OFL-SourceHanSansSC.txt) 的固定字形子集。emoji 分类数据取自 [Unicode 17.0](https://www.unicode.org/Public/17.0.0/ucd/emoji/emoji-data.txt)，采用 [Unicode License V3](assets/UNICODE-LICENSE.txt)。

日常构建不需要重新生成字型。维护时使用 `python3 tools/generate_glance_font.py /path/to/NotoSansSC.ttf`（FontTools 4.61.1、`lv_font_conv` 1.5.3），以及在安装锁定的 LVGL 依赖后运行 `python3 tools/generate_glance_display_fonts.py`。当前 Noto Sans SC 源文件 SHA-256 为 `a3041811a78c361b1de50f953c805e0244951c21c5bd412f7232ef0d899af0da`。
