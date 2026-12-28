# 脏金・拟音二版：营地交互与睡觉

所有输出基于真实实录，不含生成器振荡器、程序噪声、游戏原版音频、音乐或人声。
只做素材截取、单声道、轻度高低通 EQ、短淡变和音量调整；没有人工混响或改变速度/音高。
NPC 对话无实际交易动作，音效缩短为衣袖、衣料、地图纸张及微弱物件/台面接触；床为真实身体床面运动、被褥、木框承重等。
游戏参考：《The Outer Worlds》声音设计团队访谈（[A Sound Effect](https://www.asoundeffect.com/the-outer-worlds-sound/)），只借鉴短时、柔和、基于真实道具的拟音思路，未下载成品游戏音效。

## 已核验的源录音（CC0 1.0）
创作者明确授权商业使用、修改和再分发；致谢为可选但仍记录。BigSoundBank 使用网页公开的原始 WAV；Freesound 使用公开 HQ MP3（并非登录后下载的无损原文件）。
每个源文件对应同名 JSON 含原网页、实际媒体 URL、作者、许可、日期和 SHA-256；原录音/公开预览编码均留在 RecordedSources/Camp。

- BSB_0575_belt — [Leather belt and buckle handling](https://bigsoundbank.com/belt-buckle-s0575.html) · Joseph SARDIN · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Original licensed WAV as published
- BSB_0576_canvas — [Canvas bag hitting floor, nine takes](https://bigsoundbank.com/canvas-bag-on-floor-s0576.html) · Joseph SARDIN · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Original licensed WAV as published
- BSB_0785_paper — [Paper handling](https://bigsoundbank.com/paper-s0785.html) · Joseph SARDIN · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Original licensed WAV as published
- BSB_1104_coat — [Synthetic coat rubbed by hand in recording](https://bigsoundbank.com/synthetic-coat-rubbed-s1104.html) · Joseph SARDIN · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Original licensed WAV as published
- BSB_1190_plate — [Small plate set or removed on wood](https://bigsoundbank.com/small-plate-set-on-table-s1190.html) · Joseph SARDIN · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Original licensed WAV as published
- BSB_2805_map — [Large paper map handling](https://bigsoundbank.com/road-map-10-s2805.html) · Joseph SARDIN · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Original licensed WAV as published
- BSB_3056_wood — [Oak flooring creak, one take](https://bigsoundbank.com/squeaking-parquet-6-s3056.html) · Joseph SARDIN · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Original licensed WAV as published
- BSB_3060_wood — [Oak flooring creak](https://bigsoundbank.com/squeaking-parquet-10-s3060.html) · Joseph SARDIN · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Original licensed WAV as published
- FS_150445_bed — [Real bed and sheet motion, getting in/out of bed](https://freesound.org/people/SpliceSound/sounds/150445/) · SpliceSound · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Published high-quality MP3 preview; original WAV requires registration and is not used.
- FS_555307_jacket — [Jacket cloth movement, Rode NT4 Zoom H5](https://freesound.org/people/Nox_Sound/sounds/555307/) · Nox_Sound · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Published high-quality MP3 preview; original WAV requires registration and is not used.
- FS_856380_bed — [Real bedsheets and blankets, body turning over; no vocals](https://freesound.org/people/adina.trx/sounds/856380/) · adina.trx · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Published high-quality MP3 preview; original WAV requires registration and is not used.
- FS_870604_cotton — [Heavy cotton clothing movement, personally recorded](https://freesound.org/people/CHallSmith/sounds/870604/) · CHallSmith · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) · Published high-quality MP3 preview; original WAV requires registration and is not used.

## 成品与实际剪辑段落

| SoundWave | 总时长 | 源（实际秒段 → 输出位置） | 峰值 dBFS | RMS dBFS |
|---|---:|---|---:|---:|
| SW_MF_NpcForeman_01.wav | 0.297s | FS_870604_cotton 20.470–20.747s → 0.000s; BSB_2805_map 0.329–0.603s → 0.003s | -14.7 | -33.1 |
| SW_MF_NpcForeman_02.wav | 0.313s | FS_870604_cotton 9.461–9.754s → 0.000s; BSB_0785_paper 12.257–12.455s → 0.065s | -15.4 | -33.4 |
| SW_MF_NpcSmith_01.wav | 0.330s | FS_555307_jacket 1.917–2.227s → 0.000s; BSB_0575_belt 2.713–2.963s → 0.035s | -14.9 | -31.6 |
| SW_MF_NpcSmith_02.wav | 0.324s | FS_870604_cotton 50.840–51.140s → 0.000s; BSB_0575_belt 1.109–1.413s → 0.000s | -15.0 | -34.2 |
| SW_MF_NpcAppraiser_01.wav | 0.326s | FS_555307_jacket 13.304–13.610s → 0.000s; BSB_1190_plate 0.344–0.547s → 0.045s | -15.6 | -31.4 |
| SW_MF_NpcAppraiser_02.wav | 0.323s | FS_870604_cotton 24.180–24.480s → 0.000s; BSB_1190_plate 17.399–17.702s → 0.000s | -15.5 | -31.9 |
| SW_MF_NpcBuyer_01.wav | 0.320s | FS_870604_cotton 63.400–63.700s → 0.000s; BSB_0785_paper 1.285–1.554s → 0.015s | -16.2 | -31.1 |
| SW_MF_NpcBuyer_02.wav | 0.340s | FS_555307_jacket 16.122–16.442s → 0.000s; BSB_0785_paper 9.218–9.503s → 0.015s | -15.6 | -29.3 |
| SW_MF_NpcBroker_01.wav | 0.320s | FS_870604_cotton 49.040–49.340s → 0.000s | -14.9 | -30.9 |
| SW_MF_NpcBroker_02.wav | 0.308s | FS_555307_jacket 15.826–16.114s → 0.000s; BSB_0575_belt 2.001–2.283s → 0.006s | -15.3 | -29.1 |
| SW_MF_NpcBank_01.wav | 0.294s | FS_555307_jacket 0.316–0.582s → 0.000s; BSB_0785_paper 8.204–8.455s → 0.023s | -16.2 | -31.2 |
| SW_MF_NpcBank_02.wav | 0.309s | FS_870604_cotton 32.736–33.005s → 0.000s; BSB_0785_paper 4.550–4.832s → 0.007s | -15.5 | -34.9 |
| SW_MF_NpcEnforcer_01.wav | 0.282s | FS_870604_cotton 48.430–48.692s → 0.000s; BSB_0576_canvas 0.020–0.221s → 0.046s | -15.0 | -32.3 |
| SW_MF_NpcEnforcer_02.wav | 0.320s | FS_870604_cotton 29.040–29.340s → 0.000s; BSB_0576_canvas 4.157–4.435s → 0.018s | -14.6 | -32.2 |
| SW_MF_NpcGeneric_01.wav | 0.320s | FS_555307_jacket 14.900–15.200s → 0.000s | -15.1 | -31.7 |
| SW_MF_NpcGeneric_02.wav | 0.320s | BSB_1104_coat 3.480–3.780s → 0.000s | -15.4 | -32.4 |
| SW_MF_BedSettle_01.wav | 1.180s | FS_150445_bed 16.890–18.046s → 0.000s | -12.2 | -31.3 |
| SW_MF_BedSettle_02.wav | 1.144s | FS_150445_bed 0.092–1.212s → 0.000s; BSB_3060_wood 0.037–0.466s → 0.200s | -13.0 | -33.1 |
| SW_MF_BedSettle_03.wav | 1.294s | FS_150445_bed 35.300–36.570s → 0.000s; BSB_0576_canvas 5.022–5.282s → 0.115s | -13.0 | -32.9 |
| SW_MF_BedSettle_04.wav | 1.257s | FS_856380_bed 77.059–78.292s → 0.000s; BSB_3056_wood 0.180–0.865s → 0.193s | -14.2 | -30.9 |

完整每层 EQ、淡变、增益及文件哈希见 CAMP_EDIT_DECISIONS.json。
输出均 48kHz/16bit PCM/mono。
