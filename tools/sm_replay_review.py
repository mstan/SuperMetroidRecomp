#!/usr/bin/env python3
"""Owner-operated scenario selector and persistent notes for replay review."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import sys
import time

sys.path.insert(0,str(Path(os.environ.get('SNESRECOMP_ROOT',Path(__file__).resolve().parents[1]/'snesrecomp'))/'tools'))
from sneslib.client import GameplayClient


def stamp():
    return datetime.now(timezone.utc).isoformat(timespec='milliseconds')


def atomic_json(path, value):
    temporary=path.with_suffix('.tmp')
    temporary.write_text(json.dumps(value,indent=2),encoding='utf-8')
    temporary.replace(path)


class ReviewGame:
    def __init__(self, root, headless=False):
        self.root=root
        self.manifest=json.loads((root/'manifest.json').read_text())
        self.runtime=root/'runtime';self.runtime.mkdir(exist_ok=True)
        if self.manifest.get('mods_root'):
            mods=Path(self.manifest['mods_root'])
            shutil.copytree(mods,self.runtime/'mods',dirs_exist_ok=True)
        (self.runtime/'saves').mkdir(exist_ok=True)
        (self.runtime/'notes').mkdir(exist_ok=True)
        self.player=root/'player';self.player.mkdir(exist_ok=True)
        source=Path(self.manifest['exe'])
        self.exe=self.player/source.name
        if not self.exe.exists():
            shutil.copy2(source,self.exe)
            for dll in source.parent.glob('*.dll'):shutil.copy2(dll,self.player/dll.name)
            for name in ('assets',):
                if (source.parent/name).exists():shutil.copytree(source.parent/name,self.player/name)
            if (source.parent/'keybinds.ini').exists():shutil.copy2(source.parent/'keybinds.ini',self.player/'keybinds.ini')
        if hashlib.sha256(self.exe.read_bytes()).hexdigest()!=self.manifest['binary_sha256']:
            raise RuntimeError('Review binary differs from the prepared states. Prepare a new review bundle.')
        self.headless=headless;self.process=None;self.client=None;self.logs=[]
        self.case=None;self.paused=True

    def command(self, command):
        reply=self.client.query(command,retry=False)
        if 'error' in reply or reply.get('ok') is False:raise RuntimeError(f'{command}: {reply}')
        with (self.runtime/'controller-commands.jsonl').open('a',encoding='utf-8') as f:
            f.write(json.dumps(dict(at=stamp(),command=command,reply=reply))+'\n')
        return reply

    def close(self):
        if self.process and self.process.poll() is None and self.client:
            self.command('runtime_quit')
            self.process.wait()
        if self.client:self.client.close();self.client=None
        if self.process and self.process.poll() is None:
            raise RuntimeError('The test game is still running without a control connection; preserve it for inspection.')
        self.process=None
        for f in self.logs:f.close()
        self.logs=[]

    def start(self,case,source=1):
        self.close();self.case=case
        with socket.socket() as s:
            s.bind(('127.0.0.1',0));port=s.getsockname()[1]
        config=(f'[General]\nAutosave=0\nRunAhead=0\nSkipLauncher=1\nDisableFrameDelay={int(self.headless)}\n'
                f'[Graphics]\nFullscreen=0\nWindowSize=960x540\nWindowScale=3\nRenderer={"software" if self.headless else "auto"}\nVSync=0\nNewRenderer=1\nNoSpriteLimits={int(self.manifest.get("no_sprite_limits",True))}\n'
                f'[Sound]\nEnableAudio=1\nVolume={0 if self.headless else 100}\nAudioFreq=32000\nAudioChannels=2\nAudioSamples=512\n'
                f'[Controller]\nSourceP1={source}\nSourceP2=0\nSourceP3=0\nSourceP4=0\n'
                '[GamepadMap]\nEnableGamepad1=true\nEnableGamepad2=false\nEnableGamepad3=false\nEnableGamepad4=false\n'
                f"[KeyMap]\nPause=Shift+p\nPauseDimmed=p\n[Rewind]\nEnabled={int(case.get('rewind_enabled',False))}\n")
        (self.runtime/'config.ini').write_text(config,encoding='utf-8')
        aspect=self.manifest.get('aspect','16:9')
        fps=self.manifest.get('presentation_fps',120)
        (self.runtime/'sm-video.ini').write_text(f'[SuperMetroidVideo]\nEnhancedRenderer=1\nAspect={aspect}\nPresentationEnabled={int(fps>0)}\nPresentationFPS={fps}\n'
            f"HudAnchored={int(case['hud'])}\n"
            f"NeighboringRoomLogic={int(case.get('neighboring_logic',True))}\n"
            f"SeamlessRooms={int(case.get('seamless',True))}\n"
            f"ContinuousRoomsEnabled={int(case.get('connected_rooms',True))}\n",encoding='utf-8')
        env=os.environ.copy()
        for key in list(env):
            if key.startswith(('SDL_','SM_','SNESRECOMP_')):env.pop(key)
        env.update(SM_REPLAY_RECORD='1' if self.manifest.get('record_replay',True) else '0',SNESRECOMP_DEBUG_PORT=str(port))
        if self.headless:
            env.update(SDL_VIDEODRIVER='dummy',SDL_VIDEO_DRIVER='dummy',SDL_AUDIODRIVER='dummy',SDL_AUDIO_DRIVER='dummy')
        run=case['id']+'-'+datetime.now().strftime('%H%M%S')
        replay_dir=self.runtime/'replays'/run
        replay_dir.mkdir(parents=True,exist_ok=True)
        env['SM_REPLAY_DIR']=str(replay_dir)
        self.logs=[(self.runtime/(run+'-stdout.log')).open('wb'),(self.runtime/(run+'-stderr.log')).open('wb')]
        self.process=subprocess.Popen([str(self.exe),'--config',str(self.runtime/'config.ini'),'--paused','--no-launcher',self.manifest['rom']],
            cwd=self.runtime,env=env,stdout=self.logs[0],stderr=self.logs[1],creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
        self.paused=True
        while True:
            if self.process.poll() is not None:raise RuntimeError('Game exited; see runtime logs.')
            client=GameplayClient(port,timeout=.5)
            try:client._ensure_connected();self.client=client;break
            except OSError:client.close();time.sleep(.1)
        self.client.timeout=None;self.client._sock.settimeout(None)
        self.command('frame');self.reset()
        atomic_json(self.root/'session.json',dict(pid=self.process.pid,port=port,scenario=case['id'],paused=True,started=stamp()))

    def reset(self):
        self.client.begin_frame_steps();self.command('set_controller 0')
        slot=self.case['slot']
        source=self.root/self.case.get('state_file',f'states/save{slot}.sav')
        expected=self.case.get('state_sha256')
        if expected and hashlib.sha256(source.read_bytes()).hexdigest()!=expected:
            raise RuntimeError('The prepared scenario state has changed.')
        shutil.copyfile(source,self.runtime/f'saves/save{slot}.sav')
        self.command(f'loadstate {slot}')
        self.command('step 3')
        self.paused=False;self.pause()
        state=self.state()
        if state['room']!=self.case['room'] or state['game_state']!=self.case.get('game_state',8):
            raise RuntimeError(f'Wrong scene after load: {state}')
        self.command('clear_controller')
        override=self.command('get_controller')
        if override.get('p1_active') or override.get('p2_active'):
            raise RuntimeError(f'Input override was not released: {override}')
        return dict(state=state,override=override)

    def state(self):
        data=bytes.fromhex(self.command('read_ram 700 1280')['hex'])
        def word(a):return struct.unpack_from('<H',data,a-0x700)[0]
        return dict(room=word(0x79b),game_state=word(0x998),x=word(0xaf6),y=word(0xafa),
                    camera=[word(0x911),word(0x915)],health=word(0x9c2),frame=self.command('frame'))

    def play(self):
        self.command('clear_controller');self.command('runtime_resume')
        result=self.command('continue');self.paused=False
        return result

    def pause(self):
        # Park host playback as well as releasing any debugger frame gate.
        # Otherwise a stepped frame can prevent the host consuming its pause.
        if not self.process:return None
        if self.paused:return self.command('frame')
        self.command('runtime_pause');self.command('continue')
        while not (result:=self.command('runtime_status'))['paused']:
            time.sleep(.02)
        self.paused=True
        return result

    def capture(self,prefix):
        relative='notes/'+prefix+'.bmp'
        self.command('screenshot '+relative)
        state=self.state()
        return dict(screenshot='runtime/'+relative,state=state)


def run_ui(root):
    import tkinter as tk
    from tkinter import ttk,messagebox
    game=ReviewGame(root)
    path=root/'observations.json'
    notes=json.loads(path.read_text()) if path.exists() else dict(version=1,binary_sha256=game.manifest['binary_sha256'],scenarios={})
    panel_title=game.manifest.get('title','Super Metroid replay review')
    window=tk.Tk();window.title(panel_title)
    window.geometry(f'720x740+{max(20,window.winfo_screenwidth()-760)}+40');window.minsize(670,660)
    style=ttk.Style();style.configure('Title.TLabel',font=('Segoe UI',15,'bold'))
    body=ttk.Frame(window,padding=16);body.pack(fill='both',expand=True)
    ttk.Label(body,text=panel_title,style='Title.TLabel').pack(anchor='w')
    ttk.Label(body,text=game.manifest.get('instructions','Independent setups. Loading or restarting resets only this private test game.'),wraplength=670).pack(anchor='w',pady=(4,8))
    listing=tk.Listbox(body,height=6,font=('Segoe UI',11),exportselection=False)
    listing.pack(fill='x')
    for case in game.manifest['scenarios']:listing.insert('end',case['id']+'   '+case['title'])
    listing.selection_set(0)
    controls=ttk.Frame(body);controls.pack(fill='x',pady=10)
    source=tk.StringVar(value='Keyboard')
    ttk.Label(controls,text='Input:').pack(side='left')
    input_choice=ttk.Combobox(controls,textvariable=source,values=['Keyboard','Controller'],state='readonly',width=12)
    input_choice.pack(side='left',padx=(5,12))
    status=tk.StringVar(value='Choose a scenario and click Play to open it paused.')
    title=tk.StringVar();steps=tk.StringVar();expected=tk.StringVar();clip=tk.StringVar()
    ttk.Label(body,textvariable=title,font=('Segoe UI',12,'bold'),wraplength=670).pack(anchor='w',pady=(3,5))
    ttk.Label(body,textvariable=steps,wraplength=670,justify='left').pack(anchor='w',pady=4)
    ttk.Label(body,textvariable=expected,wraplength=670,justify='left').pack(anchor='w',pady=4)
    ttk.Label(body,textvariable=clip,foreground='#555555',wraplength=670).pack(anchor='w',pady=5)
    ttk.Separator(body).pack(fill='x',pady=7)
    ttk.Label(body,text='Your notes - what happened, where, and the movement that triggered it:').pack(anchor='w')
    text=tk.Text(body,height=6,font=('Segoe UI',11),wrap='word',undo=True);text.pack(fill='both',expand=True,pady=6)
    verdict=ttk.Frame(body);verdict.pack(fill='x',pady=5)
    history=tk.StringVar()
    ttk.Label(body,textvariable=history,wraplength=670).pack(anchor='w',pady=4)
    ttk.Label(body,textvariable=status,foreground='#174e7a',wraplength=670).pack(anchor='w',pady=5)
    ttk.Label(body,text='Keyboard: arrows move | X jump | S fire | Z run | Return Start | Right Shift Select\nClick the game to play. Initial setup is paused. Closing this panel closes its test game.',wraplength=670,foreground='#555555').pack(anchor='w',pady=5)
    current=[None]

    def save_draft():
        if current[0]:
            row=notes['scenarios'].setdefault(current[0]['id'],dict(observations=[]))
            value=text.get('1.0','end-1c')
            if row.get('draft')!=value:
                row['draft']=value;notes['updated']=stamp();atomic_json(path,notes)

    def describe(case):
        title.set(case['title']);steps.set(case['steps']);expected.set(case['expected'])
        clip.set(case.get('reference','Prepared current-build scenario')+
                 ' | '+game.manifest.get('aspect','16:9')+' | '+('HUD at edges' if case['hud'] else 'Centered HUD'))
        row=notes['scenarios'].get(case['id'],{});events=row.get('observations',[])
        history.set('Not reviewed yet.' if not events else 'Saved observations: '+str(len(events))+' | Latest: '+events[-1]['status']+' | Earlier failures remain in history.')

    def safe(action):
        try:action()
        except Exception as e:status.set(str(e));messagebox.showerror('Review setup',str(e))

    def load():
        save_draft();case=game.manifest['scenarios'][listing.curselection()[0]]
        status.set('Loading '+case['id']+'...');window.update_idletasks()
        game.start(case,2 if source.get()=='Controller' else 1)
        current[0]=case;text.delete('1.0','end');text.insert('1.0',notes['scenarios'].get(case['id'],{}).get('draft',''))
        describe(case);status.set('Paused and ready. Click Play, then click the game window.')

    def play():
        selected=game.manifest['scenarios'][listing.curselection()[0]]
        if not game.process or game.case['id']!=selected['id']:
            load();return
        game.play();status.set('Playing. Use Pause here to freeze a problem; Save screenshot + note records the current view.')

    def pause():
        game.pause();status.set('Paused. Write your observation, or click Play to continue.')

    def restart():
        selected=game.manifest['scenarios'][listing.curselection()[0]]
        if not game.process or game.case['id']!=selected['id']:
            load();return
        save_draft();game.reset();status.set('Scenario restored and paused. Click Play to retry.')

    def record(value):
        if not game.process or game.case['id']!=current[0]['id']:
            raise RuntimeError('Open the selected scenario with Play or Load selected before recording its result.')
        save_draft();case=current[0]
        game.pause()
        prefix=datetime.now().strftime('%Y%m%d-%H%M%S-%f')+'-'+case['id']
        evidence=game.capture(prefix)
        row=notes['scenarios'].setdefault(case['id'],dict(observations=[]))
        row['observations'].append(dict(at=stamp(),status=value,note=text.get('1.0','end-1c'),**evidence))
        notes['updated']=stamp();atomic_json(path,notes);describe(case)
        status.set('Paused. Saved '+value+' with screenshot. Notes: observations.json')

    ttk.Button(controls,text='Load selected (paused)',command=lambda:safe(load)).pack(side='left',padx=3)
    ttk.Button(controls,text='Restart',command=lambda:safe(restart)).pack(side='left',padx=3)
    ttk.Button(controls,text='Play',command=lambda:safe(play)).pack(side='left',padx=3)
    ttk.Button(controls,text='Pause',command=lambda:safe(pause)).pack(side='left',padx=3)
    input_choice.bind('<<ComboboxSelected>>',lambda event:safe(load) if game.process else None)
    for label,value in [('Bug found','Bug found'),('Pass (reviewed)','Pass'),('Defer','Deferred'),('Save screenshot + note','Note')]:
        ttk.Button(verdict,text=label,command=lambda value=value:safe(lambda:record(value))).pack(side='left',padx=(0,6))
    def autosave():
        save_draft();window.after(3000,autosave)
    def close():
        save_draft();game.close();window.destroy()
    window.protocol('WM_DELETE_WINDOW',close)
    def selected(event=None):
        if game.process and not game.paused:game.pause()
        save_draft();case=game.manifest['scenarios'][listing.curselection()[0]]
        current[0]=case;describe(case)
        text.delete('1.0','end');text.insert('1.0',notes['scenarios'].get(case['id'],{}).get('draft',''))
    listing.bind('<<ListboxSelect>>',selected)
    selected();window.after(3000,autosave)
    try:window.mainloop()
    finally:game.close()


def verify(root):
    game=ReviewGame(root,headless=True);results=[]
    try:
        for case in game.manifest['scenarios']:
            game.start(case);before=game.state()
            game.command('screenshot '+case['id']+'-selector.bmp')
            game.client.begin_frame_steps()
            game.command('set_controller right');step=game.command('step 8');game.command('clear_controller')
            after=game.state();assert after['game_state']==case.get('game_state',8),(case,after)
            assert after['frame']['frame']>before['frame']['frame'],(before,after)
            game.play();time.sleep(.05);game.pause();time.sleep(.05)
            stopped=game.command('frame');time.sleep(.05)
            assert game.command('frame')['frame']==stopped['frame']
            game.pause();assert game.command('frame')['frame']==stopped['frame']
            evidence=game.capture('selector-check-'+case['id'])
            results.append(dict(id=case['id'],before=before,after=after,step=step,controller=game.command('get_controller'),evidence=evidence))
            print(case['id']+' selector load/input/release passed',flush=True)
        # Exercise the same atomic notes format without marking owner acceptance.
        check=root/'selector-storage-check.json'
        atomic_json(check,dict(status='Automated storage check, not owner review',results=results))
        assert json.loads(check.read_text())['results']==results
    finally:game.close()


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--root',required=True,type=Path);p.add_argument('--verify',action='store_true')
    a=p.parse_args();verify(a.root.resolve()) if a.verify else run_ui(a.root.resolve())
