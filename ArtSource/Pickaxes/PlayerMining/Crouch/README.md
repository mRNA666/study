# 矿工单膝低姿动作

仅用于第三人称全身，沿用游戏内矿工蒙皮和 SK_Mannequin，不改人物比例、权重、原始骨架、手握点和第一人称动作。

| 动作 | 时长 | 设计 |
|---|---:|---|
| CrouchIdle | 2.0 秒 | 右膝落地，左脚前支撑，右手持镐 |
| CrouchWalkFwd / Back | 0.8 秒 | 左右脚交替支撑的低姿步态，约100.4 / 84.8 cm/s基准步速 |
| CrouchWalkLeft / Right | 0.6 秒 | 不交叉的侧向低步态，约88.0 cm/s基准步速 |
| CrouchSwing | 0.4 秒 | 与待机相同单膝支撑，右手单次挥镐 |

使用30fps、89条UE骨轨、原地播放，位移仍由CharacterMovement处理。走动时不能让右膝贴地拖滑；因此右膝触地的静态低姿在移动时切到双脚交替支撑。碰撞与相机保持既有蹲姿116cm / 101cm设定。

使用原始动作源 ../OneHandV2/PlayerMining_TP.blend，打开该文件后台执行 author_crouch.py。生成 PlayerMining_TP_Crouch.blend 和对应 FBX（仅骨架及动画轨道）。生成脚本默认拒绝覆盖；只有备份后明确传 -- --replace-generated 才替换本模块新生成文件。import_crouch.py 只将本模块六段 FBX 重新导入现有 /Game/Pickaxe/Animations/OneHand/AN_Pickaxe_TP_Crouch*，骨架仍为 SK_Mannequin。

preview_crouch.py / render_with_pickaxe.py 对工程实际矿工网格与铁镐进行离线编辑器渲染。0.942576等比尺度下162个采样帧模型最高114.574cm，最低0cm。待机与挥镐的右膝、右靴尖、左靴底最低点分别约0.068、0.002、0cm。真实铁镐与腿/躯干的三角面以及双臂与腿逐帧无相交；这是资产几何检查，而非游戏联机或运行时碰撞测试。最终预览、接地数据和历史备份位于 Saved/CrouchVoice_20261227/KneelV4。
