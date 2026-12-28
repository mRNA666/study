# Revision 2 Footstep recordings — sources and cue edit list

All audible content comes from CC0 real human footsteps; no game audio extraction, program-generated noise/oscillation, added music, microphone capture or reverb. Exact raw source originals (BWF WAV) are retained in RecordedSources/Footsteps.

License: CC0 1.0 Universal / public-domain equivalent; source author permits editing, commercial use and redistribution. https://bigsoundbank.com/licenses.html

|Source ID|Title & author|Original source page|SHA-256 of downloaded WAV|
|---|---|---|---|
|0085|Step on gravels — Pierre|[https://bigsoundbank.com/step-on-gravel-s0085.html](https://bigsoundbank.com/step-on-gravel-s0085.html)|7c079413e32fe6f93225aa8d3a15f538c2c5c4f38c7c07f9b957bc30f26e254e|
|0510|Footsteps on gravels #1 — Joseph SARDIN|[https://bigsoundbank.com/steps-on-gravels-s0510.html](https://bigsoundbank.com/steps-on-gravels-s0510.html)|346f52d1529a960a849d480aba5de9fb0819936aeb85238c58cdb90a504bdbb8|
|3216|Footsteps on Gravels #4 — Joseph SARDIN & Axeline T.|[https://bigsoundbank.com/footsteps-on-gravels-4-s3216.html](https://bigsoundbank.com/footsteps-on-gravels-4-s3216.html)|8e7f5bdecf9729c32e040a08027dcb9735d3eab34b49535bcd2852d8bd6daf18|
|0606|Step, Shoe on Stone Staircase — Joseph SARDIN|[https://bigsoundbank.com/step-shoe-on-stone-staircase-s0606.html](https://bigsoundbank.com/step-shoe-on-stone-staircase-s0606.html)|0a1291ca97d6c63ea00777d20e27ff39cd48093c6a3a0da74dc47b21b9a56bf0|

Raw WAV download URIs published in the source-page AudioObject metadata:
- [#0085](https://bigsoundbank.com/UPLOAD/bwf-en/0085.wav)
- [#0510](https://bigsoundbank.com/UPLOAD/bwf-en/0510.wav)
- [#3216](https://bigsoundbank.com/UPLOAD/bwf-en/3216.wav)
- [#0606](https://bigsoundbank.com/UPLOAD/bwf-en/0606.wav)

## Exact cuts and layers

|Cue|Main source|Time interval in source (seconds)|Channel (0=L/mono, 1=R)|Real heel (source #0606, seconds; placement relative to output start)|Duration|Peak dBFS|
|---|---|---|---|---|---|---|
|SW_MF_StepCamp_01.wav|#3216|4.400000–4.743000|1|1.476–1.805; offset -0.014000s|343.0ms|-4.7|
|SW_MF_StepCamp_02.wav|#3216|6.527000–6.835000|0|2.256–2.610; offset -0.008000s|308.0ms|-4.7|
|SW_MF_StepCamp_03.wav|#3216|7.216000–7.602000|1|3.037–3.356; offset 0.000000s|386.0ms|-5.5|
|SW_MF_StepCamp_04.wav|#3216|8.574000–8.931000|1|7.514–7.853; offset -0.004000s|357.0ms|-7.47|
|SW_MF_StepCamp_05.wav|#3216|12.733000–13.105000|1|8.252–8.599; offset -0.004000s|372.0ms|-8.03|
|SW_MF_StepCamp_06.wav|#3216|22.413000–22.754000|1|20.076–20.420; offset -0.010000s|341.0ms|-7.06|
|SW_MF_StepMine_01.wav|#0085|0.598000–0.835000|0|—|237.0ms|-6.54|
|SW_MF_StepMine_02.wav|#0510|1.175000–1.468000|0|—|293.0ms|-4.7|
|SW_MF_StepMine_03.wav|#0085|2.877000–3.215000|0|—|338.0ms|-5.31|
|SW_MF_StepMine_04.wav|#0510|6.663000–6.984000|0|—|321.0ms|-4.7|
|SW_MF_StepMine_05.wav|#0085|5.587000–5.938000|0|—|351.0ms|-4.7|
|SW_MF_StepMine_06.wav|#0510|9.368000–9.765000|0|—|397.0ms|-4.7|

Camplike sound is the authentic mountain-path contact with the low body of a separate real shoe/stone recording aligned under the transient. The mine sounds use complete single gravel steps, switching source recordings for roughness diversity, not pitch-shifting duplicates. Edits include only channel selection, excerpt, gentle filters, level and edge fades. The low heel-layer offset can be negative: only its portion overlapping the main cue is included. See the script and JSON for exact gain and sample metadata.
