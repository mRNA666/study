# 矿工下蹲动作源

这套动画仅用于第三人称全身；沿用游戏内矿工蒙皮和 `SK_Mannequin`，不改变原模型、比例、权重、握点或第一人称动作。

|动作|时长|设计|
|---|---:|---|
|CrouchIdle|2.0 秒|循环，右手持镐，双脚落地|
|CrouchWalkFwd / Back|0.8 秒|原地步态；标准步速约100.4 / 84.8 cm/s|
|CrouchWalkLeft / Right|0.6 秒|不交叉的宽站距侧步；标准步速约88.0 cm/s|
|CrouchSwing|0.4 秒|右手单次挥镐，保留站姿原作的时间节奏|

每条序列使用 30 fps，有89条UE骨轨；原地播放，不提供角色位移。角色移动与网络由 CharacterMovement 负责。前后左右按实际水平速度/该方向的标准步速调整播放倍率。四个移动方向各有独立姿态，并非后走简单反放前走。

原始参考：`../OneHandV2/PlayerMining_TP.blend`。运行后台 Blender 时以该文件为输入，将 `author_crouch.py` 作为脚本。第一次生成到本目录；想替换这次生成的文件需明确传入 `-- --replace-generated`，应先备份。它使用实际骨链长度和膝盖弯曲平面解双段腿IK，约束每一帧的接地脚并保留脚踝朝向；双臂单独解算，手腕和手指保持既有握姿。源动作在 `PlayerMining_TP_Crouch.blend`。FBX 只导出骨架和动作，用 `import_crouch.py` 在编辑器导入；目标只包含 `/Game/Pickaxe/Animations/OneHand/AN_Pickaxe_TP_Crouch*` 这六段动画。

`preview_crouch.py` 和 `render_with_pickaxe.py` 使用工程内真实矿工 `ArtSource/PlayerMiner/DirtyGold_Miner.blend` 作为输入，只在内存预览和输出检查文件。以模型在游戏内的0.942576等比尺度计算，六条动作的162个采样帧含矿帽最高113.51 cm，低于116 cm蹲姿胶囊高度；每帧至少有一只脚贴地。此数据针对无坡度的模型空间，不是实机顶障或网络测试。

