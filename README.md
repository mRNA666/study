# 脏金 / Dirty Gold

**Unreal Engine 5.9 · C++ · 第一人称挖矿与交易 · 单人 / 1–4 人局域网联机**

开局的 4,000 币刚好够买一次砂岩矿洞的开采权。下矿后，你有 180 秒沿着露出岩壁的金晶往深处挖。回营后，可以马上卖给黑商，也可以等双数日的正规买家，冒着其他人先用完收购配额的风险。第 12 天结束时，**净资产最高的玩家获胜**。

[技术实现](#技术实现) · [玩法与数值](#玩法与数值) · [编译与运行](#编译与运行) · [局域网联机](#局域网联机) · [操作](#操作)

![营地实景，矿井两侧分布着正规买家、铁匠铺和银行](ArtSource/Menu/T_MenuCampBackground.png)

> 项目仍在开发中。[旧版 Demo（夸克网盘）](https://pan.quark.cn/s/7ddce42cf69b?pwd=NDR7) 提取码 `NDR7`。下文介绍当前分支，旧版体验包的矿洞和联机功能与源码有差异。

## 技术实现

以两名玩家同时挖一面墙为例。一镐可能跨过几个分块，也可能只削掉岩石，刚好露出下一层金矿。服务器要算清这一镐切下多少黄金，客户端要显示最新的缺口，下一镐还得在物理碰撞更新前命中新岩壁。

| 功能 | 关键技术 | 阅读推荐 |
| --- | --- | :---: |
| [SDF 实时可破坏地形](#sdf-实时可破坏地形) | 隐式曲面、布尔差集、体积采样 | ⭐⭐⭐⭐⭐ |
| [程序化矿洞生成](#程序化矿洞生成) | Kruskal、并查集、回路、Perlin Noise | ⭐⭐⭐⭐⭐ |
| [Marching Cubes 网格重建](#marching-cubes-网格重建) | 等值面提取、边插值、梯度法线 | ⭐⭐⭐⭐⭐ |
| [多线程异步网格重建](#多线程异步网格重建) | 线程池、任务合并、版本检查 | ⭐⭐⭐⭐⭐ |
| [多人动态地形同步](#多人动态地形同步) | 服务器权威、RPC、属性复制 | ⭐⭐⭐⭐⭐ |
| [矿洞空间分块与按需生成](#矿洞空间分块与按需生成) | 空间索引、分帧生成、局部更新 | ⭐⭐⭐⭐⭐ |
| [自定义 SDF 射线检测](#自定义-sdf-射线检测) | 包围盒裁剪、符号变化、二分查找 | ⭐⭐⭐⭐ |
| [程序化黄金矿脉生成](#程序化黄金矿脉生成) | 隐式几何、加权采样、曲面投影 | ⭐⭐⭐⭐ |
| [岩石悬浮碎块清理](#岩石悬浮碎块清理) | 三角形连通分量、网格拓扑、跨块检查 | ⭐⭐⭐⭐ |
| [多人断线重连](#多人断线重连) | 身份校验、席位恢复、状态同步 | ⭐⭐⭐⭐ |
| [多人经济与交易系统](#多人经济与交易系统) | UE Gameplay Framework、共享市场、交易校验 | ⭐⭐⭐ |
| [房间创建与加入](#房间创建与加入) | Listen Server、IPv4、房间码直连 | ⭐⭐⭐ |

### SDF 实时可破坏地形

矿洞用有符号距离场（SDF）描述岩体。对空间中的点 `p`，岩石内部取负值，空气取正值，零等值面就是岩壁。每次挥镐在命中处减去一个球，分块保存球心、半径和本次切到的金矿标识。

```cpp
// d 是当前岩体在 p 处的场值，center 和 p 使用同一坐标系
d = FMath::Max(d, radius - FVector::Distance(p, center));
```

球心处的第二项等于正的半径，原本的实心岩石就变成了空气。依次应用历史挖洞记录，重建时便能还原连续的凹坑。结算前先对**动镐前**的岩体采样，已经挖空的区域不会再次贡献岩石体积。

源码见 [DigVolume.cpp](Source/study/DigVolume.cpp) 的 `FDigFieldView::EvalSDF` 和 `ADigVolume::CarveAt`。

### 程序化矿洞生成

1. **布置房间。** 在随机旋转的 4 × 4 网格上放置 16 个节点，入口固定在原点，其余节点随机偏移。连接横纵相邻节点，得到 24 条候选边。
2. **保证连通。** 给每条边分配随机权重，按权重升序执行 Kruskal。并查集判断两个房间是否已经连通，先选出 15 条边形成生成树，再补回 4–7 条边，让玩家能绕路返回入口。
3. **把线变成通道。** 沿垂直于连线的方向偏移中点，将每条边折成两段。点到线段的最近距离减去通道半径，就得到带圆头的通道轮廓。房间用起终点重合的线段表示，所有轮廓取最小值形成平面并集。
4. **生成洞底、洞顶和岩壁。** 二维 Perlin 噪声控制地势，按 55 cm 高差塑造台阶。三维噪声叠加洞壁起伏和岩层纹理。生成器估算空腔体积，再调整水平缩放，让不同布局的目标体积接近 5,000 m³。

源码见 [StudyProceduralMine.h](Source/study/StudyProceduralMine.h) 的 `FLayout`、`PlanarDistance`、`CaveDistance` 和 [MineGenerator.cpp](Source/study/MineGenerator.cpp) 的 `BuildContinuousMine`。

### Marching Cubes 网格重建

每块岩体边长 **200 cm**，按 **12.5 cm** 采样，每轴有 16 个单元、17 个采样点。代码按 XY 列缓存平面距离、地板和顶板高度，沿 Z 轴采样时复用这些值。

UE 的 `FMarchingCubes` 根据单元八个角的符号确定表面穿过哪些边，在边上插值求零点，再将三角形写入 `FDynamicMesh3`。相邻分块共用矿洞坐标系，岩石顶点法线由场值在三个方向上的中心差分计算，减少块边界处的明暗接缝。金晶单独建网格，使用逐面法线保留棱角。

源码见 [DigVolume.cpp](Source/study/DigVolume.cpp) 的 `BuildDigMesh` 和 `BuildFixedGoldMesh`。

### 多线程异步网格重建

- **游戏线程**为分块递增请求版本号，复制场参数和挖洞记录。线程池中的每个任务独立持有生成器和输入数据，计算期间无需访问 Actor 或组件。
- **结果回到游戏线程**后，先检查弱引用和版本号。假设第 7 版还在计算，玩家又连挖两次，第 7 版结果会被丢弃，接下来直接按第 9 版重建。
- **控制并发和碰撞开销。** 根据逻辑核心数把常规并发上限设在 2–6 个任务之间，慢帧降低上限。挖掘后的网格更新与碰撞烘焙分开处理，连续挖掘会重置 0.35 秒的碰撞计时器。

源码见 [DigVolume.cpp](Source/study/DigVolume.cpp) 的 `StartMeshJob`、`ApplyMeshResult`、`FlushPhysics` 和 [StudyDigMeshComponent.cpp](Source/study/StudyDigMeshComponent.cpp)。

### 多人动态地形同步

客户端通过 `ServerRequestDig` 发送瞄准点。服务器检查对局阶段、角色状态、下矿计时和挥镐冷却，从服务端角色视点沿瞄准方向重新检测命中，再按岩层和工具等级确定开挖半径。

服务器把同一镐的修改写入所有受影响的分块，汇总切下的矿量，最多生成一个掉落物。**网络传输的是生成参数和挖掘记录**。分块初次复制时带上种子和缩放，后续 `DigHoles` 发生变化时，客户端通过 `OnRep_DigHoles` 排队重建，无需逐次发送整块顶点和三角形。

源码见 [studyCharacter.cpp](Source/study/studyCharacter.cpp) 的 `ServerRequestDig_Implementation`、`CarveStudyDigHit` 和 [DigVolume.cpp](Source/study/DigVolume.cpp) 的 `PostNetInit`、`OnRep_DigHoles`。

### 矿洞空间分块与按需生成

初始规划先筛出穿过洞穴内表面的分块，从入口向外分批创建。完全埋在岩层中的部分保留在距离场中，暂时无需构建可见网格。生成器按帧耗时调节每帧创建数量，并限制等待网格就绪的分块数。

玩家向墙内深挖时，生成器根据挖掘球覆盖的三维网格坐标补建含岩石的分块，缓存已确认的空块。射线和挖掘查询通过空间索引查找附近分块。跨边界的一镐会更新相邻块，每个受影响的块独立重建。

源码见 [MineGenerator.cpp](Source/study/MineGenerator.cpp) 的 `EnsureContinuousChunksForBrush` 和 [DigVolume.cpp](Source/study/DigVolume.cpp) 的 `QueryContinuousChunks`。

### 自定义 SDF 射线检测

碰撞体可能还保留着上一镐之前的墙面。为让连续挥镐能击中新露出的岩壁，挖掘使用独立的命中检测。

1. 用场景遮挡物限制射线长度，再用分块包围盒裁出有效区间。
2. 沿射线步进，找到场值从正变为非正的区间。当前采样参数下步长为 2 cm，经过 **8 次二分**，区间宽度最多剩下约 0.0078 cm。这是求交区间的宽度，网格分辨率仍由采样间距决定。
3. 若已清理碎块且网格版本最新，直接与保留的三角形求交，避免命中已删除的石片。再比较可见金晶和岩壁的距离，先碰到金晶时将挖掘中心放在晶体根部。

源码见 [studyCharacter.cpp](Source/study/studyCharacter.cpp) 的 `FindStudyDigHit` 和 [DigVolume.cpp](Source/study/DigVolume.cpp) 的 `TraceDigSurface`、`TraceGoldSurface`。

### 程序化黄金矿脉生成

**岩壁上露出的金晶大小，不能直接说明矿脉有多深。** 生成器用矿洞种子和空间格坐标确定候选点，沿距离场梯度把候选点投影到原始洞壁，避开电梯区域。随后从 7 种矿脉配置中加权抽样，分别决定表面晶体数量、宽度、埋深和分支。宽阔的金色表面可能只是一层薄片，小露头后面也可能藏着深矿芯。

每簇矿由锚点所在分块管理，晶体用带倒角的六棱隐式体描述。挖掘前先收集可采的暴露矿体，再以 **3.125 cm** 步长估算这一镐新切下的黄金体积。只挖掉遮挡岩石时，深层矿体会露出来，留待后续开采。掉落物重量和含金量由切下的体积换算，岩层决定单块含金量上限。

源码见 [StudyProceduralMine.h](Source/study/StudyProceduralMine.h) 的 `GoldPocketProfiles`、`CollectOwnedGoldNuggets`，以及 [DigVolume.cpp](Source/study/DigVolume.cpp) 和 [DropItem.cpp](Source/study/DropItem.cpp)。

### 岩石悬浮碎块清理

切断一小块岩石后，代码用 `FMeshConnectedComponents` 按三角形邻接关系拆分网格，检查每个连通分量的边界、带符号体积和包围盒尺寸，清理符合条件的小型封闭实体或薄片。

分块边缘的一片岩石可能仍与隔壁的墙相连。对触及接缝的可疑薄片，代码扩大采样范围，重建局部原始岩体并比对顶点。只有确认它属于独立的小块才会删除，随后压紧网格数据。

源码见 [DigVolume.cpp](Source/study/DigVolume.cpp) 的 `MeasureRockFragment`、`IsDetachedAcrossChunkBoundary` 和 `PruneSmallContinuousRockFragments`。

### 多人断线重连

开局后，服务器为掉线玩家保留原有 `PlayerState`。原客户端重新输入同一房间码后，服务器校验重连凭据，确认原连接已离线，再把新控制器绑定到原席位。现金、工具、背包和债务随席位恢复，未读日报会补发。

若玩家仍在开采，服务器会等对应矿洞和客户端网格就绪，再根据日期、矿洞编号和保存的位置恢复角色。原房主必须仍在运行这场对局，房主结束房间后无法续局。

源码见 [StudyReconnectSubsystem.cpp](Source/study/StudyReconnectSubsystem.cpp) 和 [StudyMultiplayerReconnect.cpp](Source/study/StudyMultiplayerReconnect.cpp) 的 `HandleReconnectProof`、`SpawnReconnectedPawn`。

### 多人经济与交易系统

| 模块 | 职责 |
| --- | --- |
| [GameState](Source/study/studyGameState.cpp) | 复制共享时钟、市场倍率、正规买家剩余配额、工艺品货架和最终排名 |
| [PlayerState](Source/study/studyMultiplayerPlayerState.cpp) | 保存个人现金、随身与暂存黄金、库存、工艺品、工具等级和两笔债务 |
| [PlayerController 与 GameMode](Source/study/StudyM2Economy.cpp) | 通过 RPC 接收交易请求，在服务器校验玩家状态、商人类型和交互距离，返回交易结果 |
| [StudyEconomy](Source/study/StudyEconomy.cpp) | 单人与多人共用黄金买卖、工艺品交易和鉴宝规则 |

例如，两名玩家同时点击同一件工艺品时，服务器会核对货架日期、商品编号、售出标记和现金。首笔交易成功后商品立即标为已售，后到的请求收到售罄提示。跨玩家转账由[银行交易逻辑](Source/study/StudyM2BankTransfer.cpp)校验双方与金额，再更新两人的余额。

### 房间创建与加入

房主以 Listen Server 运行对局。房间码编码房主的 IPv4 地址和实际监听端口，客户端在本地解码后直连。默认 UDP 7777 使用 8 位码，其他端口使用 11 位码。多网卡主机可查看各地址对应的备用码。

多人模式保留营地 `Camp` 作为持久世界，服务端和客户端使用一致的实例名流送矿洞关卡。同一矿洞的玩家共享挖掘进度，各自计算剩余开采时间。

源码见 [StudyLanRoomSubsystem.cpp](Source/study/StudyLanRoomSubsystem.cpp)、[StudyMineLevel.cpp](Source/study/StudyMineLevel.cpp) 和 [studyMultiplayerGameMode.cpp](Source/study/studyMultiplayerGameMode.cpp)。

## 玩法与数值

单人模式有 **3 名模拟对手**。多人模式支持 **1–4 名真人**，房主可独自开局，空位不会补入模拟对手。每天从 08:00 开始，默认每个游戏小时对应现实中的 60 秒。

### 下矿与工具升级

每天最多购买 3 次开采权，每次最多 180 秒。下表列出默认工具在各岩层中的**单次挖掘半径**，单位为厘米。

| 岩层 | 开采权（币） | 铁镐 | 钢镐 | 合金钻 | 金刚石钻 | 单块含金量上限 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 砂岩 | 4,000 | 35 | 35 | 35 | 35 | 1 g |
| 石灰岩 | 8,000 | 20 | 35 | 35 | 35 | 2 g |
| 页岩 | 12,000 | 10 | 20 | 35 | 35 | 3.5 g |
| 花岗岩 | 20,000 | 0 | 10 | 20 | 35 | 5 g |

- **升级**　找铁匠逐级支付 8,000、15,000、50,000 币。铁镐无法挖动花岗岩，升级到钢镐后才可开挖。
- **运输**　背包承重 50 kg，负重越高移动越慢。走近入口电梯卸货区可自动暂存黄金，回营时暂存和随身黄金一起入库。
- **返营**　开采时间耗尽会自动返营。20:00 仍在矿洞会收取最多 2,000 币晚归费，现金最低扣至零。

参数见 [StudyGameRules.h](Source/study/StudyGameRules.h) 和 [StudyMineLevel.cpp](Source/study/StudyMineLevel.cpp)。

### 营地交易与每日结算

| 营地设施 | 玩法 |
| --- | --- |
| 黄金黑商 | 可整批或部分卖金。个人报价受当日行情、市场成交量和好感影响。掺黄铜可能被识破、罚款并降低好感 |
| 正规买家 | 双数日按 1,000 币/g 收购，共享初始配额 2,000 g。开放日剩余不足 300 g 时补至 300 g，掺假有抽检风险 |
| 工艺品柜台与听泉鉴宝 | 每天上架 8 件，先到先得。每件花 500 币可鉴定真实含金量，再选择出售渠道 |
| 银行与放贷处 | 银行额度 20,000 币、日息 4%。放贷处额度 100,000 币、日息 10%。两笔债务独立计息，多人可在银行免费转账 |
| 轮盘赌台 | 自愿下注，18 红、18 黑、1 绿。红黑命中返还 2 倍，绿色命中返还 36 倍，均含本金 |
| 床 | 单人睡觉换日，多人在线成员全部准备后换日。等待时可按 E 起床，次日查看日报 |

20:00 后停止出售开采权、黄金和工艺品买卖以及借还款。鉴宝、工具升级、轮盘和多人转账仍可使用。多人第 12 天需同时满足 20:00 收工和在线成员全部准备，才进入最终结算。

**净资产 = 现金 + 黄金折现值 + 工艺品账面价值 − 未偿债务**

[资产排行](Source/study/StudyAssetRanking.h)将库存、暂存和随身黄金按本人当前黑市实际报价折现。平时按 Tab 可查看自己的精确金额和对手的约数。终局公开每人的完整账本，净资产相同者并列。

### 矿洞导航与交互反馈

- [矿洞小地图](Source/study/StudyMineMinimap.cpp)用种子和缩放重建平面轮廓，叠加附近的挖掘痕迹，标出电梯位置。
- [近距离语音](Source/study/StudyRoomVoiceSubsystem.cpp)在 4 米内保持原音量，随后逐渐衰减，24 米外静音。营地和不同矿洞之间隔离，发声时名牌上方显示麦克风和声波。
- [角色挖掘](Source/study/studyCharacter.cpp)区分击中岩石、挖到金矿和工具受阻等反馈。[轮盘](Source/study/RouletteTable.cpp)读取静态网格 LOD0 的材质槽和三角形位置，按角度生成盘面颜色查找表。

## 编译与运行

需要 Windows、Unreal Engine 5.9 和支持 UE C++ 开发的 Visual Studio 工具链。仓库包含矿工角色、第一人称手臂、所需模板角色资源、营地及四张矿洞地图。

1. 执行 `git clone https://github.com/mRNA666/study.git`。
2. 右键 [study.uproject](study.uproject)，选择 **Generate Visual Studio project files**。
3. 打开 `study.sln`，选择 **Development Editor / Win64**，编译 `studyEditor`。
4. 用 UE 5.9 打开项目，默认地图为 `/Game/Maps/Camp`。在编辑器中点击 **Play**，从主菜单选择单人游戏或多人游戏。

## 局域网联机

1. 房主选择 **多人游戏 → 创建房间**，进营地后按 **F7** 复制房间码，发给同一局域网的玩家。
2. 其他玩家选择 **多人游戏 → 加入游戏**，粘贴房间码。若房主有多个网卡，按 **F8** 查看连接记录，选择与其他玩家同网段的备用码。
3. 人到齐后到床边按 **E** 准备。在线成员全部准备即可开局，开局后只接受原玩家重连。

房间码只用于定位局域网地址，不能充当密码，也不提供公网中继或 NAT 穿透。连接失败时可查阅[局域网联机排查](Docs/局域网联机排查.md)。

## 操作

| 按键 | 功能 |
| --- | --- |
| WASD / 空格 / 左 Ctrl | 移动 / 跳跃 / 按住下蹲，头顶有障碍时保持蹲姿 |
| 鼠标左键 / E | 按住挖掘 / 拾取、交互、准备或起床 |
| T / B / Tab | 开关头灯 / 工艺品背包 / 实时资产排行 |
| 数字键 / 方向键或滚轮 / Enter | 选择对话选项 / 滚动或翻页 / 确认 |
| V | 多人按住说话，设置中可切换自由麦 |
| F7 / F8 | 房主复制房间码 / 查看联机诊断 |
| Esc | 关闭面板或打开设置。单人暂停，联机时共享时钟继续推进 |
| R | 单人终局后再开一局 |

设置中可调整音量、头灯亮度、鼠标灵敏度和麦克风模式。

## 项目文档与资源

[玩法设计](Docs/PRD.md) · [主菜单设计](Docs/MainMenuRedesign_20261228.md) · [交互音效](Docs/InteractionFoley_20261228.md) · [录音来源](Docs/RecordedFoleyV2_Credits.md) · [Epic 模板资源与许可](Docs/Epic_Template_Assets.md)
