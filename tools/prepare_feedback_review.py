#!/usr/bin/env python3
"""Prepare isolated current-build room and presentation review scenarios."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct
import time
from sm_progression_qa import Rom, Session, path_to

def enter_ceres_encounter(game,rooms):
    # Ceres rooms upload shared Mode-7 scenery along the route. A direct
    # hop from Zebes reaches collision geometry without that graphics setup.
    game.command('loadstate 2');game.step(3);game.invincible=False
    for door in path_to(rooms,game.state()['room'],0xe0b5):game.transition(door)
    game.step(90)

def prepare_scenery(a):
    out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);(out/'states').mkdir()
    features=['super-metroid.map-hud/pause-map','super-metroid.map-hud/world-map']
    game=Session(a.exe,a.rom,out/'preparation',wide=True,capture_profile=False,
                 features=features,connected_rooms=False,aspect='Fit',preserve_mod_defaults=True)
    rooms=Rom(a.rom).rooms()
    manifest=dict(version=1,title='Super Metroid - Scenery review',exe=str(a.exe.resolve()),
        rom=str(a.rom.resolve()),binary_sha256=hashlib.sha256(a.exe.read_bytes()).hexdigest(),
        aspect='Fit',presentation_fps=0,no_sprite_limits=False,mods_root=str(out/'preparation/mods'),features=features,
        setup='Original door loader, equipment/health grants, cinematic start selection and map knowledge grants. '
              'Kraid defeat uses the existing diagnostic death-phase helper and the game sets its own boss flag. '
              'These are prepared views, not evidence of unassisted progression.',scenarios=[])
    slot=0
    review_doors={0x91f8:0x896a,0x92fd:0x8916,0x93fe:0x8a12,
                  0xd340:0xa5d0,0x9ad9:0x8d06,0xa59f:0x91b6,0xe0b5:0xabac}
    def save(title,steps,expected,connected=False):
        nonlocal slot
        slot+=1;game.command('clear_controller');game.command('savestate 1');game.step(2)
        state=game.snapshot(f'scenery-{slot:02}')
        source=game.output/'saves/save1.sav';state_file=f'states/scenery-{slot:02}.sav'
        shutil.copyfile(source,out/state_file)
        case=dict(id=f'SC-{slot:02}',title=title,slot=1,state_file=state_file,room=state['room'],game_state=state['state'],
            hud=True,connected_rooms=connected,seamless=connected,steps=steps,expected=expected,
            reference='Prepared current-build scenery scenario',state=state,
            state_sha256=hashlib.sha256(source.read_bytes()).hexdigest())
        manifest['scenarios'].append(case)
        (out/'manifest.json').write_text(json.dumps(manifest,indent=2),encoding='utf-8')
        print(f"Prepared {case['id']}: {title}",flush=True)
    def enter(room,reset=True):
        if reset:game.command('loadstate 0');game.step(3)
        game.invincible=True
        game.write(0x9a2,struct.pack('<HHHH',0x7125,0x7125,0x1007,0x1007))
        for at in (0x911,0x915,0x917,0x919,0x91d,0x91f,0x921,0x923):game.word(at,0)
        door=next(d for value in rooms.values() for d in value['doors']
                  if d['destination']==room and d['pointer']==review_doors[room])
        game.transition(door)
        game.step(10)
    def phase(targets):
        # A finite scene-preparation workload, not an elapsed-time watchdog.
        for _ in range(1500):
            if game.word(0x1f51) in targets:return
            game.step(8)
        raise RuntimeError(f'Authored cinematic did not reach {targets}; scene={game.state()}')
    try:
        game.boot();game.command('savestate 2');game.step(2)
        game.land();game.command('savestate 0');game.step(2)
        for title,room in [('Landing Site',0x91f8),('Parlor',0x92fd),('West Ocean',0x93fe),
                           ('Plasma Spark',0xd340),('Green Brinstar / Etecoons',0x9ad9)]:
            enter(room)
            save(title+' - rock and room edges',
                 'Move toward the room edges, scroll in both directions and resize the window. Inspect rock, door frames and open passages.',
                 'Added rock should match this room and remain behind the correct layers. Real passages and secrets stay intact.')
        enter(0xa59f)
        save('Kraid - ceiling before and during the rise',
             'Move into the encounter and watch the ceiling as Kraid rises. Pause to inspect the original screen edges.',
             'The extended ceiling should look whole and its added pieces should disappear with the original destruction.')
        result=game.boss_assist(frames=300,phase=True)
        if not result['defeated']:raise RuntimeError('Kraid defeat preparation did not run the game completion handler.')
        manifest['kraid_setup']=result
        # Reload through the original door with the real victory flag intact.
        # A forced early death can leave the encounter's floor/actor residue.
        enter(0xa59f,reset=False)
        save('Kraid - defeated ceiling',
             'Move across the room and inspect the ceiling and surrounding walls.',
             'No added ceiling remains after its original pieces are destroyed; surrounding scenery stays coherent.')
        game.write(0xd908,bytes([1]*6));game.step(1,'start');game.step(180)
        if game.state()['state']!=15:raise RuntimeError('Defeated-boss map did not open.')
        save('Map - defeated boss artwork',
             'Scroll to Kraid on the Brinstar map and inspect the boss symbol and defeat mark.',
             'The original boss artwork uses its defeated colours and cross after the game sets the victory flag.')
        enter_ceres_encounter(game,rooms)
        save('Ceres / Ridley - framed encounter',
             'Play the reveal, move across the room and resize the window wider and narrower.',
             'The encounter retains its original framing. Staged objects do not appear early in side margins; HUD stays readable.')
        game.command('loadstate 0');game.step(3);game.invincible=False
        game.word(0x998,34);game.word(0x1f51,0xc11b)
        phase({0xc345})
        save('Opening - Ceres station in space',
             'Play through the station explosions and departure. Inspect both sides of the screen and the fade.',
             'Stars continue across the wider display. The station, nebula and gunship remain unique and enter at the proper time.')
        phase({0xc79c})
        save('Opening - Zebes reveal and approach',
             'Play through the planet reveal, title and ship approach. Inspect the stars, mosaic and side margins.',
             'There is one planet, with coherent stars and no seams, repeated nebula or premature ship.')
        enter(0x9ad9);game.write(0xd908,bytes([1]*6));game.step(1,'start');game.step(180)
        if game.state()['state']!=15:raise RuntimeError('Map preparation did not reach the pause map.')
        for title,steps,expected in [
            ('Map - boss symbols','Scroll to the boss symbols. Compare their artwork and placement.',
             'Original Super Metroid boss symbols are readable and correctly positioned.'),
            ('Map - elevator destinations','Scroll to each visible elevator destination label.',
             'The original area-name artwork is readable, correctly coloured and aligned.'),
            ('Map - layers, scrolling and world view','Scroll to the map edges. Press X for World, use L/R to zoom and the D-pad to pan, then X/B to return.',
             'Labels and markers stay attached to cells and remain inside the map frame at every zoom.')]:
            save(title,steps,expected)
        # A separately initialized CR state preserves the actual runtime's
        # resident-room state rather than changing a setting after load.
        game.close()
        game=Session(a.exe,a.rom,out/'connected-preparation',wide=True,capture_profile=False,
                     features=features,connected_rooms=True,aspect='Fit',preserve_mod_defaults=True)
        game.boot();game.land();game.command('savestate 0');game.step(2)
        for title,room in [('West Ocean',0x93fe),('Green Brinstar / Etecoons',0x9ad9)]:
            enter(room)
            save(title+' - Continuous Rooms',
                 'Move through the nearby doorway and inspect the wall texture, doorway and connected scenery in both directions.',
                 'Real connected scenery and passages retain ownership; rock fills do not cover them or change traversal.',True)
    finally:game.close()

def prepare_scenery_followup(a):
    """Re-prepare only reported cases, retaining the earlier accepted record."""
    seed=a.seed_review.resolve();previous=json.loads((seed/'manifest.json').read_text())
    out=a.out.resolve();out.mkdir(parents=True,exist_ok=False);(out/'states').mkdir()
    features=previous['features'];rooms=Rom(a.rom).rooms()
    manifest=dict(previous,title='Super Metroid - Scenery follow-up',exe=str(a.exe.resolve()),
        binary_sha256=hashlib.sha256(a.exe.read_bytes()).hexdigest(),rom=str(a.rom.resolve()),
        mods_root=str(out/'preparation/mods'),scenarios=[],previous_review=str(seed),
        instructions='Earlier passes remain accepted. Review only the listed cases.',
        setup='Fresh original-ROM setup and native door loading in this build. Defeated Kraid is reached through '
              'the diagnostic death handler and reloaded through the original door; no victory flag is granted.')
    game=None
    try:
        for connected,ids in ((False,('SC-03','SC-04','SC-07','SC-09')),(True,('SC-16','SC-16B'))):
            if a.scenery_cases:ids=tuple(k for k in ids if k in a.scenery_cases)
            if not ids:continue
            if game:game.close()
            directory=out/('connected-preparation' if connected else 'preparation')
            game=Session(a.exe,a.rom,directory,wide=True,capture_profile=False,features=features,
                         connected_rooms=connected,aspect='Fit',preserve_mod_defaults=True)
            game.boot();game.command('savestate 2');game.step(2)
            game.land();game.command('savestate 0');game.step(2)
            for ident in ids:
                original=next(c for c in previous['scenarios'] if c['id']==('SC-16' if ident=='SC-16B' else ident))
                if ident=='SC-09':enter_ceres_encounter(game,rooms)
                else:
                    game.command('loadstate 0');game.step(3);game.invincible=True
                    game.write(0x9a2,struct.pack('<HHHH',0x7125,0x7125,0x1007,0x1007))
                    for at in (0x911,0x915,0x917,0x919,0x91d,0x91f,0x921,0x923):game.word(at,0)
                    pointer={'SC-03':0x8a12,'SC-04':0xa5d0,'SC-07':0x91b6,'SC-16':0x8d06,'SC-16B':0x8cee}[ident]
                    door=next(d for room in rooms.values() for d in room['doors'] if d['pointer']==pointer)
                    game.transition(door);game.step(10)
                if ident=='SC-03':
                    for at,value in ((0x9c6,50),(0x9c8,50),(0x9ca,20),(0x9cc,20)):game.word(at,value)
                    game.word(0x9d2,0)
                if ident=='SC-04':
                    # Bypass only the encounter prerequisite. The original
                    # grey-door link handler still draws/unlocks the cap;
                    # this case reviews its scenery, not the enemy quota.
                    width=game.word(0x7a5)
                    for slot in range(40):
                        header=game.word(0x1c37+2*slot)
                        if header in (0xc842,0xc848,0xc84e,0xc854) and game.word(0x1c87+2*slot)==2*(22*width+46):
                            game.word(0x1cd7+2*slot,0xbdb2);break
                    else:raise RuntimeError('Expected Plasma Spark grey cap was not found.')
                if ident=='SC-07':
                    result=game.boss_assist(frames=300,phase=True)
                    if not result['defeated']:raise RuntimeError('Kraid defeat preparation did not finish.')
                    manifest['kraid_setup']=result
                    game.transition(door)
                if ident in ('SC-07','SC-16B'):game.step(150)
                game.command('clear_controller');game.command('savestate 1');game.step(2)
                state=game.snapshot(ident+'-prepared');state_file='states/'+ident+'.sav'
                source=game.output/'saves/save1.sav';shutil.copyfile(source,out/state_file)
                case=dict(original,id=ident,slot=1,state_file=state_file,state=state,
                          state_sha256=hashlib.sha256(source.read_bytes()).hexdigest())
                if ident in ('SC-03','SC-04'):
                    case.update(steps='Shoot the door and inspect it closed and open, then walk through and return.' if ident=='SC-03' else
                                'Resume to watch the prepared grey-door unlock. Inspect the rock during opening, then walk through and return. The room-clear prerequisite was bypassed for this scenery check.',
                                expected='The hatch opens onto the adjoining scenery. Rock, caps and framing stay coherent on both sides and after returning.')
                elif ident=='SC-07':
                    case.update(steps='Walk and jump away from the entrance, then inspect the defeated ceiling.',
                                expected='Samus moves normally. The extended ceiling remains absent after the real defeat.')
                elif ident=='SC-09':
                    case.update(steps='Play the reveal and resize the window. Inspect the HUD and the room together.',
                                expected='The original room composition and its HUD form one centered frame; no staged content leaks at the sides.')
                elif ident=='SC-16':
                    case.update(title='Etecoon one-way door - blocked side',steps='Shoot toward and through the grey hatch. Inspect its reverse face, then try approaching it.',
                                expected='Both faces present the blocked side as closed. The far face does not visibly open to a shot through the hatch.')
                else:
                    case.update(title='Etecoon one-way door - allowed side',steps='Shoot the blue hatch and pass through. After reaching the blocked side, turn and shoot again.',
                                expected='Both faces appear enabled from the allowed side. After arriving on the blocked side, both reflect that restriction.')
                manifest['scenarios'].append(case)
                (out/'manifest.json').write_text(json.dumps(manifest,indent=2),encoding='utf-8')
                print('Prepared '+ident+': '+case['title'],flush=True)
    finally:
        if game:game.close()

def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('exe','rom','out'):p.add_argument('--'+name,type=Path,required=True)
    p.add_argument('--scenery',action='store_true',help='Prepare the scenery, opening, framing and map review')
    p.add_argument('--seed-review',type=Path,help='Prepare only the reported scenery follow-up cases from an earlier review')
    p.add_argument('--scenery-cases',nargs='+',choices=('SC-03','SC-04','SC-07','SC-09','SC-16','SC-16B'),
                   help='Select follow-up cases without repeating accepted setups')
    a=p.parse_args()
    if a.scenery:return prepare_scenery_followup(a) if a.seed_review else prepare_scenery(a)
    out=a.out.resolve();out.mkdir(parents=True,exist_ok=False)
    (out/'states').mkdir()
    features=['super-metroid.controls/zero-mission:aim-shoulder=L,missile=off',
              'super-metroid.map-hud/laser-sight']
    game=Session(a.exe,a.rom,out/'preparation',wide=True,capture_profile=False,features=features)
    rooms=Rom(a.rom).rooms()
    manifest=dict(version=1,created=time.strftime('%Y-%m-%dT%H:%M:%S'),exe=str(a.exe.resolve()),
        rom=str(a.rom.resolve()),binary_sha256=hashlib.sha256(a.exe.read_bytes()).hexdigest(),
        aspect='Fit',mods_root=str(out/'preparation/mods'),features=features,
        setup='Current build, fresh landing, equipment/health grants, ROM door loader. Access is bypassed; no secret blocks, item bits, scroll permissions or boss victory flags are written.',
        scenarios=[])
    try:
        game.boot();game.land();game.command('savestate 0');game.step(2)
        for slot,room,door_ptr,title in (
            (1,0xacf0,0x95be,'Speed Booster Hall — right doorway and ceiling'),
            (2,0xad5e,0x9582,'Large cavern $AD5E — platforms and camera limits'),
            (3,0x91f8,None,'Aim memory and laser — Landing Site')):
            game.command('loadstate 0');game.step(3)
            game.write(0x9a2,struct.pack('<HHHH',0x7125,0x7125,0x1007,0x1007))
            for at,value in ((0x9c2,1999),(0x9c4,1999),(0x9c6,150),(0x9c8,150),
                             (0x9ca,30),(0x9cc,30),(0x9ce,20),(0x9d0,20)):
                game.word(at,value)
            if door_ptr:
                for at in (0x911,0x915,0x917,0x919,0x91d,0x91f,0x921,0x923):game.word(at,0)
                door=next(d for v in rooms.values() for d in v['doors'] if d['pointer']==door_ptr)
                assert door['destination']==room
                game.transition(door);game.step(30)
            else:
                game.step(70,'right');game.step(30)
            game.word(0x9c2,1999)
            game.command(f'savestate {slot}');game.step(2)
            state=game.snapshot(f'room-{room:04x}')
            assert state['room']==room and state['state']==8,state
            source=game.output/f'saves/save{slot}.sav'
            shutil.copyfile(source,out/f'states/save{slot}.sav')
            for hud in ((False,True) if slot<3 else (True,)):
                case=dict(id=f'SM03-{slot:02}-{int(hud)}',title=title+(' / Edges' if hud else ' / Center'),
                    room=room,slot=slot,hud=hud,state=state,camera=[game.word(0x911),game.word(0x915)],
                    state_sha256=hashlib.sha256(source.read_bytes()).hexdigest(),
                    reference='November 3 feedback; reconstructed room setup, not exact recorded inputs',
                    steps=('Move left/right and jump so the camera scrolls. Check the HUD and black covers separately. Resize the game window wide/tall; Fit follows its shape. Pause on a problem and save a note.' if slot<3 else
                           'Hold L and Down, release Down, then release/repress L. Repeat facing left and with Up. Fire while aiming; compare the laser with the cannon/shots.'),
                    expected=('HUD icons/backplates should stay at the selected screen positions. Note any moving black cover that hides useful terrain or reveals a secret. Room-edge/filler boundaries can follow the room; identify the undesirable one.' if slot<3 else
                              'L remembers your last Up/Down angle without holding it. The thicker laser starts at the displayed muzzle, follows shots and stops at walls.'))
                manifest['scenarios'].append(case)
            (out/'manifest.json').write_text(json.dumps(manifest,indent=2),encoding='utf-8')
            print(f'Prepared {room:04X}, slot {slot}',flush=True)
    finally:game.close()

if __name__=='__main__':main()
