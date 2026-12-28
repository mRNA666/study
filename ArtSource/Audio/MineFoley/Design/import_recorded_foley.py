"""Run with UE PythonScriptCommandlet. Set STUDY_FOLEY_VERIFY=1 for independent readback."""
from pathlib import Path
import json
import os
import hashlib
import re
import wave
import unreal

root=Path(unreal.Paths.convert_relative_path_to_full(unreal.Paths.project_dir())).resolve()
input_dir=root / 'ArtSource/Audio/MineFoley/Waves'
output='/Game/Audio/MineFoley'
report=root/'Saved/InteractionFoley_Recorded_20261228'
report.mkdir(parents=True,exist_ok=True)
expected = dict(JumpBoot=4,LandSoft=4,LandFirm=4,LandHeavy=4,PickSwing=4,
 HitSandstone=5,HitLimestone=5,HitShale=5,HitGranite=5,HitOre=4,HitResist=4,Rubble=4,
 NpcForeman=2,NpcSmith=2,NpcAppraiser=2,NpcBuyer=2,NpcBroker=2,NpcBank=2,NpcEnforcer=2,NpcGeneric=2,
 BedSettle=4,StepCamp=6,StepMine=6)
names=sorted(f'SW_MF_{key}_{num:02d}' for key,total in expected.items() for num in range(1,total+1))
paths=sorted(input_dir.glob('SW_MF_*.wav'))
if sorted(p.stem for p in paths)!=names: raise RuntimeError('Unexpected WAV set: '+str(set(names)^set(p.stem for p in paths)))
verify=os.environ.get('STUDY_FOLEY_VERIFY','')=='1'
if not verify:
    unreal.EditorAssetLibrary.make_directory(output)
    tools=unreal.AssetToolsHelpers.get_asset_tools()
    tasks=[]
    for p in paths:
        factory=unreal.SoundFactory()
        factory.set_editor_property('auto_create_cue',False)
        t=unreal.AssetImportTask()
        t.set_editor_property('filename',str(p))
        t.set_editor_property('destination_path',output)
        t.set_editor_property('automated',True)
        t.set_editor_property('replace_existing',True)
        t.set_editor_property('save',True)
        t.set_editor_property('factory',factory)
        tasks.append(t)
    tools.import_asset_tasks(tasks)
    for t in tasks:
        if not t.get_editor_property('imported_object_paths'): raise RuntimeError('No imported objects for '+t.get_editor_property('filename'))
records=[]
for p in paths:
    with wave.open(str(p),'rb') as raw:
        assert (raw.getframerate(),raw.getnchannels(),raw.getsampwidth())==(48000,1,2),p
        reference=raw.getnframes()/48000
        signature=hashlib.sha256(raw.readframes(raw.getnframes())).hexdigest()
    asset=unreal.EditorAssetLibrary.load_asset(f'{output}/{p.stem}')
    if not isinstance(asset,unreal.SoundWave): raise RuntimeError('Not a SoundWave: '+p.stem)
    if not verify:
        asset.set_editor_property('looping',False)
        asset.set_editor_property('loading_behavior',unreal.SoundWaveLoadingBehavior.FORCE_INLINE)
        unreal.EditorAssetLibrary.set_metadata_tag(asset,'DirtyGoldFoleyRevision','RecordedV2')
        unreal.EditorAssetLibrary.set_metadata_tag(asset,'DirtyGoldFoleyPCM_SHA256',signature)
        if not unreal.EditorAssetLibrary.save_loaded_asset(asset,only_if_is_dirty=False): raise RuntimeError('Save failed: '+p.stem)
    imported=asset.get_editor_property('asset_import_data').get_first_filename()
    if Path(imported).resolve()!=p.resolve():
        raise RuntimeError('Saved import source path mismatch: '+p.stem+' '+imported)
    dur=asset.get_editor_property('duration')
    n=asset.get_editor_property('num_channels')
    if n!=1 or abs(dur-reference)>.001 or asset.get_editor_property('looping') or asset.get_editor_property('loading_behavior')!=unreal.SoundWaveLoadingBehavior.FORCE_INLINE:
        raise RuntimeError(f'Invalid saved wave {p.stem}: duration={dur} raw={reference} channels={n}')
    if unreal.EditorAssetLibrary.get_metadata_tag(asset,'DirtyGoldFoleyRevision')!='RecordedV2' or unreal.EditorAssetLibrary.get_metadata_tag(asset,'DirtyGoldFoleyPCM_SHA256')!=signature:
        raise RuntimeError('Saved sound does not match revision metadata: '+p.stem)
    records.append(dict(asset=asset.get_path_name(),duration=round(dur,6),channels=n,loading='ForceInline',pcm_sha256=signature,revision='RecordedV2'))
(report/('verified.json' if verify else 'imported.json')).write_text(json.dumps(records,indent=2),encoding='utf-8')
unreal.log('STUDY_FOLEY_OK: {} {} SoundWaves in {} categories'.format('verified' if verify else 'imported',len(records),len(expected)))

