# M2 Camp 联机、原商人交互与主菜单说明

日期：2026-12-21（2026-12-22 第二轮更新）

> **当前最终状态以第 11 节为准。** 前文第 7 节/7.1 节与第 10 节里的 82 块旧多人矿、运行时 SDF、旧 PIE 配置属于历史排查记录。
> 当前：菜单已精简；联机是等待大厅，四人全准备才重置到第 1 天 08:00；单人/多人共用 223 块的预烘焙静态矿洞模板，只有被挖到的块才创建动态网格。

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
  `Camp` 地图默认 GameMode 仍是单人的 `BP_FirstPersonGameMode`；PIE 已固定为单玩家 Standalone，
  点 Play 先显示主菜单，只有点「创建房间/加入房间」才进入 M2。
- `Camp.umap` 的改动：
  - 原 `PlayerStart` 与新增 3 个 `PlayerStart` 共四个，位于原出生点附近，标签/名称
    `M2_CampSpawn_0..3`（Actor Tag `M2CampSpawn0..3`），单人出生也不受影响；
  - 卸货区在**矿洞里**而不在营地：`M2_MineUnloadZone`（`AUnloadZone`，`bStashOnly=true`）位于
    共享矿洞入口内侧 `(0, 6380, 100)`，触发范围 140×140×200 cm，带 120×120 cm 的简易地垫；
    旧 `ABagHUD::DrawUnloadZones` 会用红框和“卸货区”标注。（最初一版误放在 Camp 中央
    `(-120,320,100)`；现在已从营地移走并保存进 `Camp.umap`。M2 GameMode 仍保留一条幂等归位逻辑，
    防止旧地图把卸货区留在营地。）
- **每日共享矿洞（预烘焙模板 + 按需生成）**：单人 Mine1 与 M2 统一使用原单人的矿洞规格：
  `RoomSizeCm=800`、`BlockSizeCm=200`、`WallLayers=2`、`WallThicknessBlocks=2`、
  有顶、`bHasStashArea=true`，共 **223 块**。单人和多人共用 `/Game/MineTemplates/Sandstone/MineTemplate`
  这一份预烘焙模板资产；矿洞几何、初始矿块和碰撞来自静态网格资产，不再运行时跑 223 次 SDF / Marching Cubes。
  - M2 仍在当天第一次有人在「矿长」处买开采权并获准下矿时，才在 `(0, 6500, 0)` 生成 `AMineGenerator`；
    模板矿块一次挂载 8 块（只是静态网格组件初始化），实测首次点击到可传送约 1.6 秒。
  - 当前只实现一种矿洞（矿洞类型系统与类型选择留待后续）；同一天所有选择下矿的玩家进入**同一座**矿洞，
    矿块、已经挖出的洞和掉落物当天全队共享，谁先捡到掉落物就归谁的背包。
  - 背包重量/含金、开采权费用、每日次数、180 秒倒计时、矿洞暂存和库存黄金仍各自独立。
  - 换到新一天时，服务器先让仍在矿洞的人回营，再销毁上一座矿洞的全部矿块/洞/掉落/外壳及排队请求；
    新一天不会提前生成，等到当天第一次获准下矿再实例化 223 块预烘焙满矿。20:00 收工当天不重置。
  - 多人的梯子/头顶平台仍保留统一矿洞几何，但不生成单人的向导和上层暂存服务；多人卸货仍走入口红框。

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
| 矿洞卸货区 `M2_MineUnloadZone` | 在矿洞入口内侧走进红框自动调用 `RequestUnload`，不弹对话 | 原 `HandleUnloadRequest`；矿洞中=清背负并把含金记入 `StashedGoldGrams`（暂存）；回营地时 `ReturnPlayerToCampOnServer` 自动把暂存并入 `GoldGrams` |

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

之前 M2 的 H 键与 HUD 按钮已删除，卸货区按旧 Mine1 的“暂存点”语义放回矿洞里：

1. 玩家在共享矿洞挖矿、拾取，负重/含金进入 PlayerState；
2. 在矿洞入口内侧 `(0,6380,100)` 走进红框卸货区，`AUnloadZone` 在本地拥有者客户端触发
   `RequestUnload()`；服务器把 `CarriedWeightKg / CarriedGoldGrams` 清零，含金记入本人的
   `StashedGoldGrams`（暂存），**此时库存黄金 `GoldGrams` 还不变**；
3. 180 秒到点、20:00 晚归或从矿洞提前回营地时，`ReturnPlayerToCampOnServer` 会把仍在身上的
   含金也收进暂存（与旧单机 `CollectCarriedGoldFromPlayers` 一致），回到 Camp 后将暂存并入
   `GoldGrams` 库存、清空暂存；
4. 黑市整批卖金、正规买家卖金走各自 NPC 对话。

`AUnloadZone` 还是原来的触摸触发；服务端入口与之前相同（仍不校验与卸货区的距离）。
20:00 晚归仍扣 2,000 晚归费，并自动把随身金收进暂存、回营入库，不要求先走进卸货区。

## 6. AI 边界

- 单人：主菜单选「单人游戏」时旧 GameMode 正常初始化 `Rivals` 并 `TickRivals`；已实测会打印
  `[Rival] 独眼 卖了 ...` 等 AI 行为。
- M2：`AstudyMultiplayerGameMode::BeginPlay` 清空 `GI->Rivals`，不调用 `ResetRun`，
  不调用 `TickRivals/SleepToNextDay`，不创建 AI 条目；`ABagHUD` 在 M2 不创建，Rank/RankWidget
  等读取 AI 的控件也不创建；远端客户端在 `ABagHUD::BeginPlay` 也会清掉本机进图前残留的
  `GI->Rivals`；商人日显隐用 GameState 天数。
- 联机冒烟脚本会检查服务端日志没有 `[Rival]`；M2 的每日/商人/挖掘回归均未出现旧 AI 行为。

## 7. 四人连接时掉帧：原因与修复

用户在 4 人连入 Camp 时反馈严重掉帧。查看 2026-12-21 一次隐藏窗口客户端的完整日志后，
定位到最明显的一道主线程卡顿：

- 每个客户端一连接就会收到 82 个 `ADigVolume`；网络 Actor 首次生成时 `OnConstruction` 先用
  CDO 默认参数（Size=100 / Step=4）重建一次网格并物理烘焙一次，之后 `PostNetInit`/`OnRep_DigHoles`
  又用复制后的 210/10 参数重建一次 —— 一个客户端总共 **164 次** `RebuildMesh` + 164 次物理烘焙。
- 这 164 次全部发生在**同一帧**（日志帧号 37），耗时约 **5.57 秒**，表现为四人一连入/房主画面卡死。
- 此外 `ADigVolume` 没设复制频率，默认高频检查 82 个 Actor；房主在开局用每帧 4 块生成矿洞，
  每次 SDF/物理烘焙本身也要 10–30ms。

修复（都在 `DigVolume.cpp/.h`、`studyMultiplayerGameMode.cpp`）：

1. **远端的网络 Actor 不再在 `OnConstruction` 里做那次默认参数重建**；网络客户端只在
   `PostNetInit`/`OnRep_DigHoles` 收到最终参数后建一次。
2. **客户端初始/更新网格进入全局节流队列**：所有矿块共享 30ms 节拍，每帧最多重建一块；
   `ADigVolume` 临时开启 Tick，建完即关。不会再把 82 块堆在同一帧；后续挖洞更新仍立即排队。
3. **降低矿块复制频率**：`ADigVolume` 设置 `SetNetUpdateFrequency(2.0)` / `SetMinNetUpdateFrequency(0.5)`，
   不再 100Hz 空转；`CarveAt` 改洞后 `ForceNetUpdate()` 让该块的洞数组马上发送。
4. **房主矿洞生成从每帧 4 块改为 2 块**（与旧 Mine1 一致），减少开局连续帧尖峰。
5. 客户端初始建网格不再逐块写大量 `[Dig] verts/total/物理烘焙` Warning 日志；保留每 16 块的
   `[M2DigPerf] 客户端初始矿块网格进度 .../82` 汇总日志用于验收。

修复后的实测（同一台机器，`run-m2-daily-smoke.ps1 -Port 7883 -WindowedFirstClient`）：

- 隐藏窗口客户端 client1：初始 82 块从 **帧 6** 的第一块开始，到 **帧 188** 完成 82/82，
  耗时 4.17 秒；日志进度是 1/82@帧6 → 16/82@帧31 → 32/82@帧70 → 48/82@帧109 →
  64/82@帧147 → 80/82@帧184 → 82/82@帧188，不再是一帧卡 5.5 秒。
- 另外三个无头客户端也全部完成 82/82（分别约 2.70–2.79 秒，无头帧率高所以帧跨度更大），
  四个客户端均无 `ClientAdjustPosition_Implementation could not resolve` 警告。
- 这是 **1 个真实窗口客户端 + 3 个无头客户端** 的测量；没有在这台机器上做 4 个可见窗口的
   实际 FPS 采样，四人可见窗口的最终体感仍需要再试一次。掉帧修复并不减少矿洞模型总量：
   首次加入时每个客户端仍要在后台完成 82 块的 SDF 建网格（约 2.8 秒 CPU 工作），只是把它
   摊到约 4 秒的帧里，而不是一帧卡死。

> **后续（2026-12-22）**：上面是“开局预生成、所有客户端都建网格”阶段的止血测量。
> 随后查明原单人版是进 `Mine1` 后才生成矿洞，而联机版把生成提前到了 Camp 开局；现已改为
> **当天首次下矿按需生成，并且只让请求下矿的客户端建本端网格/碰撞**，连进营地的玩家既收不到
> 矿块，也不再花那 82 块的建网格 CPU。最终行为见 7.1。

### 7.1 每日共享矿洞：进入时生成、同日共享、换日刷新

**生成时机**

- `AstudyMultiplayerGameMode::BeginPlay` 不再创建矿洞，只保留卸货区旧地图归位等初始化。
- 玩家走原 Camp 的「矿长」对话，选择「买开采权并下矿」→ `RequestMineAction(true)` → 服务器
  `HandleMineActionRequest` 校验对局阶段/存活/次数/现金/收工时间。
- 校验通过后才调用 `EnsureSharedMineForToday()` 按需生成当天的 `SharedMineGenerator`（`BlocksPerFrame=2`，
  82 块）。请求先进入 `PendingMineEntries`，**此时不扣钱、不改 Zone、不传送、不计时**。
- 服务器等 `MineGenerator::IsBuildFinished()`，同时只给这名请求者发 `ClientM2PrepareMine(Revision)`；
  请求者的 `ADigVolume` 才按原有 30ms 全局节流逐块重建网格/物理烘焙。全部 82 块就绪后客户端回
  `ServerM2MineMeshesReady(Revision)`，服务器 `CompleteMineEntry` 才一次性扣 4,000、次数/总下矿 +1、
  Zone=Mine、开始 180 秒倒计时并传送。传送/加载期间不会穿到未建好的地板下。
- 同一名玩家重复点击不重复排队；等待中再按请求回营地会取消排队；断线/换天也会清理排队。
- 留在营地或后来加入的客户端会收到矿块数据的复制，但没收到对应版本的 `ClientM2PrepareMine` 就不会
  执行 82 块重建；以后他真正请求下矿时会再补建，且使用的是服务器当前已挖的最新 `DigHoles`。

**同日共享**

- 当前代码只有一种矿洞，故同一天所有获准下矿的玩家都进同一个 `SharedMineGenerator`（不按队伍/座位分房）。
  后续增加矿洞类型时，应为每个类型维护“当天该类型的实例”，让同类型的请求共用它，不同类型相互隔离；
  本轮没有伪造矿洞类型和类型选择 UI。
- 洞数组、矿块耗尽和掉落都存在于服务器这一座矿洞中，按原有属性/ Actor 复制给需要的人；
  一个人挖掉的块/洞、产生的掉落，同一天其他进入者会看到相同进度。服务器仍是唯一权威。
- 掉落物没有归属锁，仍在矿洞里的玩家谁先通过服务器的距离/视线/负重校验并先执行拾取，`WeightKg/GoldGrams`
  就加进谁的 `CarriedWeightKg/CarriedGoldGrams`；目标被先捡走/销毁后，后到请求会被拒绝。
- 矿洞入口红框仍是本人的暂存点：暂存/回营入库只写自己的 `StashedGoldGrams/GoldGrams`，不会分给同洞玩家。

**换日刷新**

- 第 12 天之前，四人完成强制注并全部准备后 `TryAdvanceDay` 先按原规则把在矿洞的人送回营地，再
  `GS->BeginNewDay()`，随后 `ResetSharedMineForNewDay()`：
  1. 销毁 `AMineGenerator` 记录的矿块、外壳板等运行时 Actor（`DestroyGeneratedActors()`）及生成器本体；
  2. 兜底销毁所有 `ADigVolume`，销毁所有 `ADropItem` 掉落；
  3. 清空 `PendingMineEntries`；`M2MineExpectedVolumes=0`、`M2MineRevision++`，作废旧客户端 ACK；
  4. 不立即重建。下一天第一次有人获准下矿时再由 `EnsureSharedMineForToday()` 生成全新 82 块（`DigHoles` 全空）。
- 20:00 只是收工，不触发刷新；全体准备成功进入下一天才刷新。刷新发生在游戏内换日，不是现实时间零点。
- 第 12 天终局锁定不换日，也不生成新一天的矿洞。

**本轮实测（2026-12-22，UE 5.9，四无头客户端 + 无头服务器）**

- 新脚本 `run-m2-mine-daily-smoke.ps1 -Port 7896` PASS：
  - 四人都在营地等 2 秒后：`Generators=0 / Volumes=0 / Drops=0 / Expected=0`，确认没有开局预生成；
  - slot0、slot1 同日通过真实客户端 RPC 请求下矿：服务器按需生成唯一一座 82 块矿，两块客户端都就绪后
    一起进入；服务器日志 `按需生成/同日共享 OK`；
  - slot0 挖一下后：`洞 4 / 掉落 1`（证明当天状态存在）；四人准备换到第 2 天：
    `换日清理：旧矿洞已清空（矿块 82、洞 4、掉落 1...）`；等待后 `Generators=0 / Volumes=0 / Holes=0 / Drops=0 / Expected=0`；
  - 第 2 天 slot2 首次请求下矿：重建全新的 82 块满矿（洞 0、掉落 0，新版本=3、新生成器），PASS。
- 本轮日志确认：第 1 天只有 slot0/slot1 的客户端收到 `ClientM2PrepareMine` 并完成 82/82 网格就绪；
  slot3 全程没有建网格。第 2 天只有 slot2 补建。没有请求下矿的客户端不再承担这轮 CPU。
- `run-m2-world-smoke.ps1` 中 slot0 单独请求到真正进入约 3.8 秒（其中服务器生成 82 块约 3.8 秒）；
  slot1/slot2 当天稍后请求时服务器矿洞已在，只需自己的客户端约 2.9–3.0 秒补建网格/碰撞后才传送。
  这是无头客户端测量，不是四可见窗口的 FPS 采样。

## 8. 自动验证

环境：UE 5.9，`studyEditor Win64 Development`。全部隐藏窗口/无头，无遗留 UE 进程。

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-state-smoke.ps1    -Port 7891
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-world-smoke.ps1    -Port 7892
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-dig-smoke.ps1      -Port 7893
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-daily-smoke.ps1    -Port 7894
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-merchant-smoke.ps1 -Port 7895
powershell -NoProfile -ExecutionPolicy Bypass -File .\Scripts\run-m2-mine-daily-smoke.ps1 -Port 7896
```

最近实测：

- `studyEditor` 编译成功。
- **2026-12-22 每日共享矿洞轮**：`state`(7891)、`world`(7892)、`dig`(7893)、`daily`(7894)、
  `merchant`(7895)、新增 `mine-daily`(7896) 六个脚本全部 PASS。`world/dig/daily/merchant` 已适配
  异步下矿：不等 `HandleMineActionRequest` 立刻返回就是 Mine，而是等服务器生成完成 + 本端网格/碰撞
  就绪后扣费、置 Zone、传送；`daily` 首次 slot1 下矿增加等待步骤后原晚归/重置断言仍通过。
  新 `mine-daily` 的按需生成、同日共享、洞/掉落清空、次日重建证据见 7.1。
- 以上五个脚本全部 PASS（四条旧脚本的服务器启动地图全部改为 `Camp?game=/Script/study.studyMultiplayerGameMode`；
  客户端校验也改为必须处于 Camp）。`state` 初次在 Camp 上曾因第四个客户端还没收到自己的
  PlayerState 导致快照失败，已在客户端报告 RPC 加上“缺状态则 0.5 秒后重试”。`world` 在卸货区/性能
  改动后的回归中遇到过“服务器已回营，但客户端快照恰好在复制前 1ms 采样”的时序抖动，
  已将回营后等客户端快照的延迟从 1.0 秒放宽到 1.8 秒，随后重跑 PASS。
- 新 `run-m2-merchant-smoke.ps1`（四个无头客户端，服务器 `-M2MerchantSmoke`）：
  1. 服务器确认 Camp 中有 矿长1 / 黑市1 / 床1 / 买家1 / 鉴宝1 / 轮盘1 / 黑社会1；
  2. 通过真实客户端对话：矿长选 0 → 扣 4,000、进 Camp 内矿洞；在矿洞中给 slot0 背负 5kg/12g，
     客户端把 Pawn 移进矿洞入口红框卸货区 → `AUnloadZone` 自动 `RequestUnload` →
     服务器 `MineStash OK ... 12.00g` → 背负清零、12g 只进暂存（库存仍 0）；随后请求提前回营 →
     `ReturnToCamp` 自动结算 → 暂存清零、库存黄金变 12g；
     再找床选 0 → 准备、再选 0 → 取消准备；
  3. 轮盘：数字页提交 500 → 颜色页选押红 → 服务器开 1 号红 → 现金 4000→4500、次数 1/3；
  4. 黑市：卖 10g（实测 ×674.20 币/g，现金 4000→10742，库存清零）；
  5. 黑社会：借 1000 → 欠款 1000；再还 500 → 欠款 500；
  6. 测试跳第 2 天：正规买家可见并可交互，卖 10g → 现金 4000→14000，额度 2000→1990；
  7. 听泉鉴宝入口按选项关闭，无报错；服务端无 `[Rival]`、无功能错误。
- 每日冒烟增加了 `-Port 7883 -WindowedFirstClient` 隐藏窗口实测：client1 日志确认加载原
  `[HUD] UMG 版 HUD 已加载`、没有旧 `[M2HUD]`、没有主菜单弹窗；服务器返回的轮盘/黑市结果
  通过 `[M2Merchant] 收到服务器消息` 出现在客户端对话层，输入锁从对话打开时正确变为锁定，日志无功能错误。
  初始矿块网格进度日志见上一节（82/82 跨 182 帧，无 `ClientAdjustPosition` 警告）。
- 修复性能与卸货区后的回归：`dig`(7882/7893)、`daily`(7894)、`merchant`(7895)、`state`(7891)、
  `world`(7892，调等待后重跑) 均通过；`merchant` 的服务器日志可见
  `MineStash OK ... 12.00g` → `ReturnToCamp ... 库存 12.00g`，证明 12g 先在矿洞卸货区暂存、
  回营后才入库存。
- 最终构建主菜单自动冒烟（隐藏窗口，副屏，`-M2MenuHostSmoke`）：
  `[Menu] 页面 -> 主菜单 → 选择模式 → 多人游戏` → `ProcessServerTravel: /Game/Maps/Camp?listen?game=/Script/study.studyMultiplayerGameMode`
  → `GameMode BeginPlay: NetMode=2` → `PostLogin：Player1 入座 slot 0 | Pawn=BP_FirstPersonCharacter_C_0`；
  确认菜单回调、主机 ServerTravel 与房主角色生成生效。（该次记录是改动前日志；现在主机会等到
  当天首次获准下矿才出现 `[M2Mine] 按需生成...`，不再在 BeginPlay 打印 `[M2Camp] ... 布置共享矿洞`。）
- 最终构建单人模式自动冒烟（`-M2MenuSingleSmoke`）：选择单人后日志仍有
  `[Rival] 铁头 轮盘押黑 500 → 摇出 18（红）没中 500 币`，旧 AI 仍正常运行。
- 已知未做的验收：没有可见桌面真人试玩、没有截屏/物理鼠标点击；菜单与商人的自动测试是通过
  开发用客户端 RPC/标志调用同一对话/菜单回调方法，不是鼠标点击 UI。

## 9. 没做 / 限制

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

## 10. 本地试玩入口：先主菜单，创建房间后才进入联机

**排查到的问题（2026-12-22）**

- 编辑器本机的 PIE 设置之前停留在 `PlayNetMode=PIE_ListenServer`、`PlayNumberOfClients=4`。
  所以点编辑器 **Play** 会自动在同一个 UnrealEditor 进程里起 1 个 Listen Server + 3 个客户端，
  4 个 PIE 世界各自完整渲染营地，全部直接进了 `Camp`，看起来就是“一点开始玩四个人已经在营地”。
- 该次 `Saved/Logs/study.log` 明确是单机 GameMode：
  `LoadMap: 127.0.0.1:17777/Game/Maps/Camp?game=/Game/FirstPerson/Blueprints/BP_FirstPersonGameMode...`、
  `Game class is 'BP_FirstPersonGameMode_C'`、3 次 `LogNet: Join succeeded`，没有进入
  `studyMultiplayerGameMode`。`ABagHUD` 又因 `NetMode != NM_Standalone` 把主菜单隐藏了。
- 因此当时的高卡顿主要是**同一台机器、同一个编辑器进程里同时跑 4 个带完整渲染的 PIE 客户端**，
  不是 M2 本地 Listen Server 本身的规则计算，也不是矿洞生成（那局连 M2 都还没进）。
  当帧日志反复出现 `LogNetPlayerMovement: Warning: CreateSavedMove: Hit limit of 96 saved moves`
  就是客户端帧率过低的迹象。若四人都在同一台机器上开四个真实窗口，GPU/CPU 渲染四份画面也会很重；
  正式本机只跑一个房主客户端，其余玩家用各自机器连进来。

**已改正的默认设置**

- 本机 `Saved/Config/WindowsEditor/EditorPerProjectUserSettings.ini` 的
  `[/Script/UnrealEd.LevelEditorPlaySettings]` 已改回
  `PlayNetMode=PIE_Standalone`、`PlayNumberOfClients=1`、`RunUnderOneProcess=True`、`bLaunchSeparateServer=False`。
- 项目 `Config/DefaultEditorPerProjectUserSettings.ini` 也写入同样的默认值，避免新环境再次默认多客户端。
- 正确流程：
  1. 编辑器重新启动后点 **Play** → 只生成 1 个 Standalone 本地玩家，初始显示主菜单（若 PIE 已加载，需等当前编辑器设置重新读取，最稳妥是关闭编辑器再开）。
  2. 主菜单 `开始游戏 → 多人游戏 → 创建房间（主机）` → `ServerTravel` 到
     `/Game/Maps/Camp?listen?game=/Script/study.studyMultiplayerGameMode`，这时才进入联机 Camp，
     并隐藏主菜单。
  3. 其他真人从各自客户端进主菜单 `开始游戏 → 多人游戏 → 填主机地址 → 加入房间`。
     只有创建/加入房间才进入 M2，不再由编辑器 Play 自动凑满 4 个本地 PIE 客户端。
- 验证：已单独用默认 `Camp` + `BP_FirstPersonGameMode` 的 Standalone 启动检查，日志只有
  `[Menu] 页面 -> 主菜单`，没有 `LogNet: Join succeeded` / `PostLogin` / `[M2Mine]`；
  证明初始是主菜单而不是开局就进联机营地。之后需要手动重新打开编辑器点 Play 再复测帧率。

## 11. 2026-12-22 第二轮：菜单、等待大厅、加入失败与预烘焙矿洞

**后续架构更新：多人模式现采用 Camp 持久关卡 + Mine1 流送子关卡，参见《技术交接-M2联机与矿洞》0.2 节。以下旧流程中直接生成在 Camp 的说法已被新架构替代。**

### 11.1 菜单

- 设置页保留主音量/头灯亮度两个滑块，删掉“退出游戏”；底部只有一个固定文字“返回”。
  从主菜单进入返回主菜单，游戏内 Esc 进入返回游戏。
- 点“开始游戏”后显示 `单人游戏`、`多人游戏` 和底部 `返回` 按钮。返回按钮与 Esc 一致，回到主菜单；
  多人房间页的返回按钮仍回到模式选择页。

### 11.2 创建房间 → 等待大厅 → 正式开始

- 创建/加入房间后 `AstudyGameState::ResetForMatch` 置为 `WaitingToStart`（第 1 天 08:00），
  `TickSharedClock` 只在 `InProgress` 推进，所以等待期间时钟完全冻结，采矿、商人、轮盘等下注全部被拒。
- 等待阶段的准备走床对话（不要求每日强制注）：床显示“准备开局/取消准备”，HUD 显示
  `等待开局 · 已准备 n/4`。3 人准备仍保持 `WaitingToStart`。
- 第 4 名真人准备后调用 `StartMatchFromWaitingRoom()`：重置所有 PlayerState 初始数据和 GameState，
  再进入 `InProgress`、第 1 天 08:00；这一步不会消耗一天。正式开局后床恢复原来的
  “完成每日强制注后准备 → 4 人全准备进入下一天”。
- 旧 `M2WorldSmoke/M2DigSmoke/M2StateSmoke/M2DailySmoke/M2MerchantSmoke/M2MineDailySmoke`
  在各自命令行标志下由服务器替测试客户端自动准备过大厅（仍走真实等待→全准备→重置），
  新 `-M2LobbySmoke` 不加捷径，专门验证等待规则。

### 11.3 加入房间失败

- `StartJoin` 只把 `bWaitingForHostJoin=true`，不再提前设置 `bMainMenuDone=true`/直接关菜单；
  多人页显示“正在连接主机”，地址输入和补丁保留，期间加入按钮禁用。
- `ClientTravel` 失败后引擎回到默认 Camp + 单人 GameMode，`AstudyGameMode::BeginPlay` 检测到
  `bWaitingForHostJoin` 会把状态转为 `bJoinFailedFallback`、写 `LastJoinError`、冻结单人 Tick，
  不再 ResetRun/启动单人 AI；ABagHUD 直接打开多人页显示红色连接失败原因。重试/创建房间/选单人都会清除此状态。
- 本地 Listen Server 正常可用；主机创建房间后必须保持运行。默认 `127.0.0.1:7777`。

### 11.4 统一 223 块矿洞与预烘焙模板

- 单人与 M2 统一使用原单人的矿洞规格：8 米内空、2 圈墙、223 块（底面 64 + 两层墙 96 + 顶面留梯子洞 63）。
  以前 M2 的 600cm/墙厚1/无暂存区/82 块配置已删除。
- 新离线工具 `UStudyMineTemplateBakeCommandlet`：
  `UnrealEditor-Cmd.exe study.uproject -run=StudyMineTemplateBake -nullrhi -unattended -nosplash`
  用现有 SDF + Marching Cubes 生成一次，把 223 个矿块保存为 `UStaticMesh`（含 ComplexAsSimple 碰撞），
  并生成资产清单 `/Game/MineTemplates/Sandstone/MineTemplate`（224 个 uasset，约 21 MB）。
- 生成器 `AMineGenerator` 优先加载该模板，`ADigVolume::BaselineMesh`/`GeneratorOrigin` 会复制给客户端。
  矿洞噪声改为按 `世界坐标 - GeneratorOrigin` 计算，因此模板在单人原点与 M2 `(0,6500,0)` 完全同形。
  M2 仍设 `bHasStashArea=true`（几何/梯子通道一致），新增 `bSpawnStashServices=false` 不生成单人向导/上层暂存服务。
- 运行时 `ADigVolume` 不再一开始就创建 `UDynamicMeshComponent`：它只有根 `SceneRoot` + 静态
  `BakedMeshComp`。初始 223 块加载静态网格与碰撞，不跑 SDF；`CarveAt` 第一次挖到某块时才
  `EnsureDynamicMeshComponent`，之后只重建受影响矿块。客户端同理：无洞直接用静态资产，有洞的块才排队重建。
- 模板矿块 8 块/帧挂载（纯静态组件初始化，比 SDF 便宜）。实测 `world` 冒烟首次从 0 挂满 223 块
  约 1.56 秒，客户端就绪/真正传送完成约 1.65 秒（之前 82 块运行时 SDF 约 3.8 秒，单人 223 块约 5.9～7 秒）；
  当天后续请求直接走已就绪的静态基线，不再等生成。
- 这些临时静态矿块不做 Lumen 网格距离场/网格卡：烘焙资产 `bGenerateMeshDistanceField=false`，
  组件设 `SetAffectDistanceFieldLighting(false)/SetAffectDynamicIndirectLighting(false)/SetVisibleInRayTracing(false)`，
  并把工程 `r.GenerateMeshDistanceFields` 设 False。若全局设 True，实测客户端会为每块同步构建 1～3 秒网格卡，
  造成数秒卡顿；关闭后本轮 world 冒烟客户端派生构建日志计数为 0。
- 换日 `ResetSharedMineForNewDay` 仍销毁当天 223 个静态/动态矿块和掉落，次日首次进入再实例化满矿模板。

### 11.5 本轮新增验证

- `Scripts/run-m2-lobby-smoke.ps1`（四个隐藏客户端，服务器 `-M2LobbySmoke`）PASS：
  四人等待 2 秒内 `Phase=WaitingToStart`、`Clock=480.00` 不动、玩法请求被拒；
  3 人准备仍等待；第 4 人准备后重置到第 1 天 08:00、`Ready=0`、每人现金 4000/次数0/未下矿，随后 `InProgress`。
- `-M2MenuJoinFailSmoke` 隐藏 Standalone 验证：初始 `[Run]` 后自动尝试 `127.0.0.1:1`，
  日志出现 `加入房间失败...停留在多人游戏页等待重试` 且之后只有主菜单→多人游戏，没有第二次单人 `[Run]`。
- 模板烘焙命令日志 `[MineBake] 结束：SUCCESS`，清单 223 块；运行时服务器日志
  `[Mine] 使用预烘焙模板...223 块`，首次进入不再出现初始 223 次 `[Dig] verts`，只有实际被挖块出现 `[Dig] verts`；
  dig 冒烟 PASS（命中后仅受影响块动态重建，掉落/拾取/回营入库正常）。
- 最终回归：`state`(7891)、`world`(7892)、`dig`(7893)、`daily`(7894)、`merchant`(7895)、
  `mine-daily`(7896)、`lobby`(7894) 全部 PASS。
