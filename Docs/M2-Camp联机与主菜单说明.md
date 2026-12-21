# M2 Camp 联机、原商人交互与主菜单说明

日期：2026-12-21

本版把上一版在 `SharedWorld` 测试地图里做的 M2 联机正式搬进原始 **`/Game/Maps/Camp`**。
玩家不再看到单独的 M2 按钮 HUD；营地里的矿长、床、黄金黑商、正规买家、听泉鉴宝、轮盘赌台、
黑社会都是原来关卡里的 NPC，主交互回到 **走近按 E → 原来的对话界面 → 选选项/填数字**。

## 1. 关卡与启动方式

- **只保留两个关卡资源**：`/Game/Maps/Camp`、`/Game/Maps/Mine1`。
  `Content/Maps/SharedWorld.umap` 与 `Content/Maps/NetTest.umap` 已删除；
  代码/脚本/配置不再引用这两个地图。
- **单人模式**：Camp ↔ Mine1 仍由原 `studyGameMode` / `studyGameInstance` 驱动，
  三个 AI 对手（铁头、独眼、疤脸）、旧结算、商人完整玩法、工艺/排行/背包都保留。
- **多人模式**：在 **Camp** 上以 URL 覆盖 GameMode 启动 Listen Server：
  `/Game/Maps/Camp?listen?game=/Script/study.studyMultiplayerGameMode`。
  `Camp` 地图默认 GameMode 仍是单人的 `BP_FirstPersonGameMode`，所以从编辑器直接点 Play
  仍是原来的单人开局。
- `Camp.umap` 的改动：
  - 原 `PlayerStart` 与新增 3 个 `PlayerStart` 共四个，位于原出生点附近，标签/名称
    `M2_CampSpawn_0..3`（Actor Tag `M2CampSpawn0..3`），单人出生也不受影响；
  - 新增一个 `M2_UnloadZone`（`AUnloadZone`，`bStashOnly=false`）在 Camp 中央
    `(-120, 320, 100)`，带 240×240 cm 的简易地面标记；旧 `ABagHUD::DrawUnloadZones`
    会用红框和“卸货区”标注。
- **共用矿洞**：M2 GameMode 在 Camp 运行时于 `(0, 6500, 0)` `SpawnActorDeferred`
  一个 `AMineGenerator`，参数沿用上一版：`RoomSizeCm=600`、`BlockSizeCm=200`、
  `WallLayers=2`、`WallThicknessBlocks=1`、有顶、`bHasStashArea=false`、
  `BlocksPerFrame=4`，82 块矿。它只在 M2 GameMode 下生成，单人 Camp 没有它。
  挖矿、掉落、拾取、洞状态复制逻辑不变；跳出 Camp 地图只传送本人。

## 2. GameInstance / GameMode / HUD 的归位

- `UstudyGameInstance` 仍是进程级对象。新增 UI/流程字段：
  - `bMultiplayerMode`：主菜单选模式/主机流程用的 UI 标记（不是玩法真值）；
  - `M2JoinAddress`：上次填写的主机地址（默认 `127.0.0.1:7777`）。
  - 进入 M2 时只清空 `Rivals`（三个 AI 不再参与联机），设置 `bMainMenuDone=true`；
    **不调用 `ResetRun`**，不把 GI 的现金/金重/天数当作 M2 状态。
- `AstudyMultiplayerGameMode`：
  - `HUDClass` 改为和单人一样的 `BP_BagHUD`/`ABagHUD`；`StudyM2HUD.*` 与
    `StudyM2HUDWidget.*` 四个文件已删除；
  - 保留原 `AstudyPlayerController`、`AstudyGameState`、`AstudyMultiplayerPlayerState`；
  - 联机真值仍只在 GameState（共享时间/天/行情/配额/准备人数）与 PlayerState（每人现金/金重/
    好感/贷款/背负/次数/准备/区域/统计）。
- `UStudyHUDWidget` 做了 M2 适配：
  - 有 `AstudyMultiplayerPlayerState` 时，时间/现金/仓库黄金/背包重量与含金/开采截止时间从
    复制的 PS 读取；背包速度/HUD数值不再读旧 GI；
  - 原左上状态框新增一行：`已准备 N/4 · 今日强制注：未完成/已完成（N/3 注）`；
  - 用原对话框区域显示商人对话和服务器返回消息；
  - M2 不显示旧单人“自己 + 三个 AI”的结算面板；加载遮罩也不再为营地里远处矿洞预热而锁住玩家。
- `ABagHUD`：
  - M2（Listen Server / Client）仍创建 `UStudyHUDWidget` 与 ESC 设置用 `UStudyMenuWidget`；
    不创建仍依赖 GI/AI 的 `UStudyRankWidget`、`UStudyShelfWidget`、`StudyBagWidget`；
  - M2 不弹开场单人主菜单；按 ESC 仍可开设置。
- `AstudyCharacter`：
  - E 交互发现 M2 PlayerState 时，走 `AstudyPlayerController::BeginM2MerchantInteraction`；
  - 对话选项/数字回调在 M2 下改走 PlayerController 的 M2 对话页/Server RPC，不再调用旧
    `AMerchant::OnDialogOption` 写 GI；
  - Tab 排行 / B 背包在 M2 下直接忽略；单人路径原样。
- `AstudyPlayerController`：删掉上一版 F/G/H/J/Tab 临时按钮键位；`Study*` 调试 Exec 仍在。

## 3. 主菜单

`StudyMenuWidget` 重做页面与交互，标题保持原样：`脏  金` / `D I R T Y   G O L D`。

- **主菜单**四个选项：`开始游戏`、`游戏说明`、`设置`、`退出游戏`。
- **开始游戏页**：`单人游戏 · 三个 AI 对手`、`多人游戏 · 四名真人，无 AI`、`返回`。
  - 单人：设置 `bMainMenuDone=true`、`bMultiplayerMode=false`，关闭菜单；原 GameMode 继续跑 AI。
  - 多人：进入多人页。
- **游戏说明页**：可滚动的长文说明（目标、挖矿、各商人规则、输赢、联机说明、操作键位）。
- **设置页**：沿用原来的主音量/头灯亮度滑块；从主菜单进入时按钮为「返回主菜单」，
  ESC 暂停进入时为「继续游戏」。
- **多人游戏页**：
  - `创建房间（主机）` → `World->ServerTravel("/Game/Maps/Camp?listen?game=/Script/study.studyMultiplayerGameMode")`；
  - `主机地址` 输入框（默认 `127.0.0.1:7777`） + `加入房间` → `ClientTravel(Address, TRAVEL_Absolute)`；
  - `返回` → 开始游戏选择页。
- ESC 键逐层返回；主菜单页不能被 ESC 直接关闭；所有按钮仍是 C++ UMG，无蓝图改动。
- 开发用命令行标志（无实际 UI 点击，只用于自动冒烟）：
  `-M2MenuSingleSmoke` 自动走 单人游戏；`-M2MenuHostSmoke` 自动走 多人游戏→创建房间。

## 4. Camp 商人对话与服务器接口

### 4.1 共同的交互链路

```
本地玩家在 Camp 走近商人/床/轮盘（HUD 提示“按 E …”）
 → AstudyCharacter::OnPickupPressed → FindNearbyMerchant
 → AstudyPlayerController::BeginM2MerchantInteraction
 → OpenOptionDialog / OpenNumberDialog（原 Character + StudyHUDWidget 对话 UI）
 → DialogChoose / DialogSubmitNumber / DialogConfirm
 → PlayerController 的 M2 对话页判断（不写任何玩法真值）
 → 已有 Server RPC 或新 Server RPC（只带选项/金额/颜色）
 → AstudyMultiplayerGameMode 校验请求者本人的 PlayerState 与 GameState
 → 修改服务器状态、属性复制回各端；轮盘/黑市/买家和借还的结果用 ClientM2Message 打开“知道了”结果页
```

`AstudyPlayerController` 新增客户端对话页（仅 UI 状态）：`MerchantMain`、`RouletteAmount`、
`RouletteColor`、`BankerBorrowAmount`、`BankerRepayAmount`，以及 `ShowM2Message`。
`ClientM2Message` 只发给收到结果的这一名玩家，不会弹在其他人屏幕上。

### 4.2 当前各 NPC / 设施

| NPC（原 Camp Actor） | E 打开后的内容 | 服务器入口 |
|---|---|---|
| 矿长 `Merchant_0` | 显示 4,000 币/180 秒/今日次数/现金；“买开采权并下矿”或“离开” | 原 `HandleMineActionRequest`；下矿扣款并只传送本人到 Camp 内共享矿洞 |
| 床 `Merchant_2` | 当前天数/准备人数；可准备时显示“准备（等待四人换天）”；已准备显示“取消准备”；强制注未完成只显示说明与离开 | 原 `RequestSetReady` / `HandleReadyRequest`（强制注门槛仍在服务器） |
| 黄金黑商 `Merchant_1` | 库存黄金、当前到手价、整批预计所得；可卖时选“卖出全部库存黄金”，20:00/无金/矿洞只显示原因 | 原 `HandleSellAllGoldRequest`（成功 `ClientM2Message` 显示结果；黑市价/好感/砸价与之前一致） |
| 正规买家 `Merchant_5` | 说明 1,000 币/g、双数日、本季额度、自己库存；可卖时选项 0 成交（额度不足按额度部分成交） | 新 `HandleSellGoldToBuyerRequest` + `ServerRequestSellGoldToBuyer`；检查营地/非矿洞/双数日/20:00/拒绝标记/库存/额度；扣额度、入账、砸价 |
| 黑社会 `Merchant_7` | 欠款/现金/可借额度；`借钱` 或 `还钱` → 数字输入 → 服务器结算 | 新 `HandleBorrowLoanRequest` / `HandleRepayLoanRequest` + Server RPC；上限 20,000 币，10% 日息仍由每日 `BeginNewDayOnServer` 滚动 |
| 轮盘 `RouletteTable_1` | 直接打开“押多少？”数字页（显示现金/今日注数/允许区间）→ 提交后打开红/黑/绿/算了选项 → 服务器随机开奖并返回结果消息 | 原 `RequestRouletteBet` / `HandleRouletteBetRequest`（37 格、2x/36x、每日 3 注、至少 1 注、20:00 规则） |
| 听泉鉴宝 `Merchant_3` | 保留 NPC、E 对话与说明页；明确提示工艺品/鉴定尚未迁移，暂不收费、不鉴定 | 无操作，仅展示 |
| 营地卸货区 `M2_UnloadZone` | 背着矿走进红框自动调用 `RequestUnload`，不弹对话 | 原 `HandleUnloadRequest`；只在营地、服务器清背负并把含金记入库存黄金 |

说明：

- 联机版黑市先支持**按当前行情整批卖出**；单人的部分卖、掺黄铜、掂量/抽查、黑市买工艺品、
  鉴宝和正规买家工艺品交易尚未迁移。当前没有隐藏这些 NPC，而是保留入口并说明未开放的部分。
- 正规买家卖金要求双数日（`GameState.DayIndex % 2 == 0`）；`AMerchant::UpdateDayGate`
  在非 Standalone 网络模式下读取 `GameState.DayIndex` 决定显隐，不再读旧 GI 天数。
- 金额/次数/日期/区域/现金等都由服务器校验；**当前尚未在服务器检查“玩家是否真的站在对应 NPC
  的交互半径内”**，原交互半径是客户端 `FindNearbyMerchant` 的检查。后续可把范围校验也加到
  各 Server RPC。
- 旧 `AMerchant::Tick/UpdateDayGate/BuildDialog/OnDialogOption` 与旧 `ARouletteTable` 的
  单人流程保留给单人模式；M2 对话不再调用旧规则的 `OnDialog*`。

## 5. 卸载 / 卸货

之前 M2 的 H 键与 HUD 按钮已删除。现在统一为：

1. 玩家在共享矿洞挖矿、拾取，负重/含金进入 PlayerState；
2. 180 秒到点、20:00 晚归或从矿洞提前回营地（`ReturnPlayerToCampOnServer`）后回到 Camp；
3. 走进 Camp 中央红色卸货区，`AUnloadZone` 在本地拥有者客户端触发 `RequestUnload()`；
4. 服务器把 `CarriedWeightKg / CarriedGoldGrams` 清零，含金加入个人 `GoldGrams` 库存；
5. 黑市整批卖金、正规买家卖金走各自 NPC 对话。

`AUnloadZone` 还是原来的触摸触发；M2 服务端入口与之前相同（仍不校验与卸货区的距离）。
20:00 晚归时仍按每日规则自动把携带金收进暂存并回营入库，不要求先走进卸货区。

## 6. AI 边界

- 单人：主菜单选「单人游戏」时旧 GameMode 正常初始化 `Rivals` 并 `TickRivals`；已实测会打印
  `[Rival] 独眼 卖了 ...` 等 AI 行为。
- M2：`AstudyMultiplayerGameMode::BeginPlay` 清空 `GI->Rivals`，不调用 `ResetRun`，
  不调用 `TickRivals/SleepToNextDay`，不创建 AI 条目；`ABagHUD` 在 M2 不创建，Rank/RankWidget
  等读取 AI 的控件也不创建；远端客户端在 `ABagHUD::BeginPlay` 也会清掉本机进图前残留的
  `GI->Rivals`；商人日显隐用 GameState 天数。
- 联机冒烟脚本会检查服务端日志没有 `[Rival]`；M2 的每日/商人/挖掘回归均未出现旧 AI 行为。

## 7. 自动验证

环境：UE 5.9，`studyEditor Win64 Development`。全部隐藏窗口/无头，无遗留 UE 进程。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-state-smoke.ps1    -Port 7871
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-world-smoke.ps1    -Port 7872
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-dig-smoke.ps1      -Port 7873
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-daily-smoke.ps1    -Port 7874
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-merchant-smoke.ps1 -Port 7875
```

最近实测：

- `studyEditor` 编译成功。
- 最终代码上以上五个脚本全部 PASS（四条旧脚本的服务器启动地图全部改为 `Camp?game=/Script/study.studyMultiplayerGameMode`；
  客户端校验也改为必须处于 Camp）。`state` 初次在 Camp 上曾因第四个客户端还没收到自己的
  PlayerState 导致快照失败，已在客户端报告 RPC 加上“缺状态则 0.5 秒后重试”，重跑 PASS。
- 新 `run-m2-merchant-smoke.ps1`（四个无头客户端，服务器 `-M2MerchantSmoke`）：
  1. 服务器确认 Camp 中有 矿长1 / 黑市1 / 床1 / 买家1 / 鉴宝1 / 轮盘1 / 黑社会1；
  2. 通过真实客户端对话：矿长选 0 → 扣 4,000、进 Camp 内矿洞、回营；床选 0 → 准备、再选 0 → 取消；
     测试给 slot0 背负 5kg/12g，客户端把 Pawn 移进 Camp 红框卸货区 → `AUnloadZone` 自动
     `RequestUnload` → 服务器 `Unload OK ... 12.00g` → 背负清零、库存黄金 0→12g；
  3. 轮盘：数字页提交 500 → 颜色页选押红 → 服务器开 1 号红 → 现金 4000→4500、次数 1/3；
  4. 黑市：卖 10g（实测 ×674.20 币/g，现金 4000→10742，库存清零）；
  5. 黑社会：借 1000 → 欠款 1000；再还 500 → 欠款 500；
  6. 测试跳第 2 天：正规买家可见并可交互，卖 10g → 现金 4000→14000，额度 2000→1990；
  7. 听泉鉴宝入口按选项关闭，无报错；服务端无 `[Rival]`、无功能错误。
- 每日冒烟增加了 `-Port 7876 -WindowedFirstClient` 隐藏窗口实测（最终构建）：client1 日志确认加载原
  `[HUD] UMG 版 HUD 已加载`、没有旧 `[M2HUD]`、没有主菜单弹窗；服务器返回的轮盘/黑市结果
  通过 `[M2Merchant] 收到服务器消息`（10 条）出现在客户端对话层，输入锁从对话打开时正确变为锁定，日志无功能错误。
- 最终构建主菜单自动冒烟（隐藏窗口，副屏，`-M2MenuHostSmoke`）：
  `[Menu] 页面 -> 主菜单 → 选择模式 → 多人游戏` → `ProcessServerTravel: /Game/Maps/Camp?listen?game=/Script/study.studyMultiplayerGameMode`
  → `[M2Camp] ... 布置共享矿洞` → `GameMode BeginPlay: NetMode=2` → `PostLogin：Player1 入座 slot 0 | Pawn=BP_FirstPersonCharacter_C_0`；
  确认菜单回调、主机 ServerTravel 与房主角色生成生效。
- 最终构建单人模式自动冒烟（`-M2MenuSingleSmoke`）：选择单人后日志仍有
  `[Rival] 铁头 轮盘押黑 500 → 摇出 18（红）没中 500 币`，旧 AI 仍正常运行。
- 已知未做的验收：没有可见桌面真人试玩、没有截屏/物理鼠标点击；菜单与商人的自动测试是通过
  开发用客户端 RPC/标志调用同一对话/菜单回调方法，不是鼠标点击 UI。

## 8. 没做 / 限制

- 黑市部分卖金、掺黄铜、抽查、买工艺品、听泉鉴宝鉴定/收费、正规买家工艺品交易未迁移到 M2。
- 银行行长现金转账（PRD 新规则）、终局清盘/小黑屋/暗投/处决/遗产/赎金未做；第 12 天只锁定玩法。
- 联机中旧 `Tab` 排行、`B` 背包、货架、播报/Morning report 未迁移；
  旧 `ABagHUD` 的货架/背包/排行只在单人创建。
- 服务器尚未校验商人/卸货区交互距离；目前依赖客户端 `FindNearbyMerchant`/重叠触发。
- M2 经济入口里黑市/轮盘结果通过 `ClientM2Message` 打开“知道了”弹窗；原单人的轮盘旋转动画
  在 M2 没有接入（服务器结算后直接显示结果文本）。
- 无存档/读档、重连完整恢复、局内语音、中途退出三选项、邀请/直连 UI（目前是 IP 直连）。
- 旧的“SharedWorld / NetTest”文档、部分旧日志前缀 `[NetTest]` 以及旧 HUD 文档描述是历史记录；
  实际代码已不再依赖这两个地图和旧按钮 HUD。
