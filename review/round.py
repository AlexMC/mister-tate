"""Guided round through the vertical favourites. Run inside omp's Python eval (it needs `tool.ask`):
    %load "~/Projects/mister-tate/review/round.py"
    await round_()            # picks up after the last game in review/favourites-done.json
Before it: only approved games are in the cab's ini, so put the next ones in first:
    await enable([v[0] for v in todo])
After it: await enable([])    # back to approved games only
"""
import json, subprocess, os, re, html as H, asyncio
R=os.path.expanduser('~/Projects/mister-tate'); RES=R+'/review/favourites-done.json'
BASE=['1943','1942','dkong','ddonpach','outzone','galagamw','mspacman','raiden','truxton']   # approved before the round
res=json.load(open(RES)) if os.path.exists(RES) else {}
todo=json.load(open(R+'/review/favourites.json'))
flips={m[1]:int(m[2]) for m in re.finditer(r'^([^#\s]\S*) flip=([01])',open(R+'/tools/games.txt').read(),re.M)}
def _cab(*a,t=75):
    try: p=subprocess.run(['tools/cab.sh',*a],cwd=R,capture_output=True,text=True,timeout=t); return (p.stdout+p.stderr).strip()
    except subprocess.TimeoutExpired: return 'TIMEOUT'
async def cab(*a,t=75): return await asyncio.to_thread(_cab,*a,t=t)
async def enable(extra):
    ok=sorted(set(BASE)|{s for s,r in res.items() if r['look']=='good'}|set(extra))
    await cab('put','tools/cab-tests/one.sh','/tmp/one.sh')
    return await cab('run',f"sh /media/fat/tate/install.sh on {' '.join(ok)} >/dev/null; grep -c 'main=tate' /media/fat/MiSTer.ini; cat /tmp/CORENAME")
async def save():
    json.dump(res,open(RES,'w'),indent=1)
    head=[l for l in open(R+'/tools/games.txt') if l[0]=='#' or l.startswith('QuarterUp')]
    open(R+'/tools/games.txt','w').write(''.join(head)+''.join(f'{s} flip={f}\n' for s,f in sorted(flips.items())))
    await cab('put','tools/games.txt','/media/fat/tate/games.txt')
def form(name,pos,extra):
    return f"""<form><p><b>{H.escape(name)}</b> ({pos}) is on and stays on until you answer.{extra}</p>
<fieldset><legend>How is it?</legend>
<label><input type="radio" name="look" value="good"> Good: steady, upright, in sync</label>
<label><input type="radio" name="look" value="upside down"> Upside down (I'll turn it right away)</label>
<label><input type="radio" name="look" value="shakes"> Upright, but shakes, bends or is cut off</label>
<label><input type="radio" name="look" value="out of sync"> Out of sync, black, or not showing</label></fieldset>
<fieldset><legend>Then?</legend>
<label><input type="radio" name="then" value="next" checked> Next game</label>
<label><input type="radio" name="then" value="stop"> Stop here, continue later</label></fieldset>
<label>Anything else <textarea name="notes"></textarea></label></form>"""
def parse(a):
    t=a if isinstance(a,str) else json.dumps(a)
    for c in (a if isinstance(a,dict) else None, a.get('details') if isinstance(a,dict) else None):
        if isinstance(c,dict) and 'look' in c: return c
    for m in re.finditer(r'\{[^{}]*\}',t.replace('\\"','"').replace('\\n',' ')):
        try:
            d=json.loads(m.group(0))
            if 'look' in d or 'then' in d: return d
        except Exception: pass
async def round_(limit=100):
    skipped=''
    for s,core,rot,path,_ in [v for v in todo if v[0] not in res][:limit]:
        name=os.path.basename(path)[:-4]; pos=f"{len(res)+1} of {len(todo)}"
        out=await cab('run',f"timeout 62 sh /tmp/one.sh {json.dumps(path[2:])} '' </dev/null 2>&1")
        if 'TIMEOUT' in out or not out: print('cab not answering at',s,out); return
        L=out.split('\n'); on='fb ' in out and f'\n{s} ' in '\n'+out and 'fb 0' not in L[-2 if 'up ' in L[-1] else -1]
        if not on:
            res[s]={'look':'not started','info':out[-300:]}; await save(); print(s,'NOT STARTED',out[-200:])
            skipped+=f"<br>({H.escape(name)} didn't start with the new picture; I skipped it and will look at it later.)"; continue
        extra=skipped; skipped=''
        while True:
            a=await tool.ask({'i':'Judging '+name[:30],'html':form(name,pos,extra)}); d=parse(a)
            if not d or 'look' not in d: print('stopped at',s,str(a)[:300]); return
            if d['look']!='upside down': break
            flips[s]=1-flips[s]; await cab('run',f"echo flip={flips[s]} > /tmp/tate.ctl; sleep 1"); await save()
            extra=' <b>I just turned it around.</b>'
        res[s]={**d,'flip':flips[s],'stats':L[1][:200]}
        for t in todo:      # the next games on the same core probably need the same turn
            if t[0] not in res and t[1]==core and t[2].lower()==rot.lower(): flips[t[0]]=flips[s]
        await save(); print(s,d)
        if d.get('then')=='stop': print('user stopped'); return
