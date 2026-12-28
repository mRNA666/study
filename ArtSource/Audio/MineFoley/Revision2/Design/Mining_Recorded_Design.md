# 脏金 · 实录拟音 2.0（移动与挖掘）

本组 52 个游戏音效由录音裁切、轻量滤波、时间对齐、叠加与音量调整制作。没有生成振荡器、合成噪声、BGM，没有从商业游戏拆包或复制已有游戏素材。原始矿岩类别不全相同时，砂岩、页岩、花岗岩等为录音编辑模拟，并非声称对真实对应岩层逐个采集。

- 核心镐击：Sadiquecat 的 Garden pickaxe hitting rock（93.828 秒、多个自然击点，原始录音双通道分别捕捉身体共鸣与撞点）；每种岩石选用不同的真实敲击片段。
- 砂岩：真实挖土落砂、干砂砾；石灰岩：实际铲取石灰石颗粒；页岩：清脆碎石及硬接触；花岗岩：实际重石碰撞与短而硬的撞点；金矿：石质镐击与短促实际金属共振；挖不动：镐击与刀刃擦石，不加入落矿声。
- 移动：Nox_Sound 登山靴在岩石上的起跳、落地和衣物动作；Joseph SARDIN 实录土路与混凝土跳跃；Pierre 的砂砾步伐。挥镐使用真实木棍/物件挥动拟音。保留自然细微变化，轻落地、重落地和挖掘不同强度。
- 所有 BigSoundBank WAV 均从发布页公告 CC0 的官方公开文件下载。Freesound 采用作者条目明示 CC0 并在播放器页面公开的 HQ 试听 MP3，不使用登录限制的原文件。无待付费或未核实的源素材。公开域授权允许改编和商业游戏分发。

Mining_Source_Credits.csv：25 个来源的标题、作者、网址、许可、文件 URL 及 SHA-256。
Mining_Edit_Timeline.csv：逐个输出 WAV 的每层原始录音起止时间、偏移、滤波与混音参数。
edit_motion_mining_recorded.py：可复现的编辑程序；使用 Unreal 自带的 libsndfile，无需安装新软件。
../Waves：新的 52 条 mono 48k/16bit PCM WAV。上一版 Waves 保留未覆盖。

主要来源：
- https://freesound.org/people/Sadiquecat/sounds/855629/
- https://freesound.org/people/Nox_Sound/sounds/558477/
- https://freesound.org/people/Nox_Sound/sounds/495390/
- https://bigsoundbank.com/fall-of-stone-s1022.html
- https://bigsoundbank.com/wheelbarrow-of-limestone-filling-s1635.html
- https://bigsoundbank.com/anvil-1-s3589.html
- CC0：https://creativecommons.org/publicdomain/zero/1.0/
- BigSoundBank 许可：https://bigsoundbank.com/licenses.html
