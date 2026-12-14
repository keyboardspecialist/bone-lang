import json, re, os, sys
TASKS = sys.argv[1]   # directory of the runner's per-agent transcripts (<agent>.output, JSON lines)
RUNS = sys.argv[2]    # the prepared runs directory
rows=[l.rstrip('\n').split('\t') for l in open(sys.argv[3]) if l.strip()]
tokens={}; flagged=[]; stats=[]
for agent, run in rows:
    rundir=f'{RUNS}/{run}'; alt=rundir.replace('/private','',1)
    first=None; last=None; out_sum=0; turns=0; outside=set(); tools=0; spawned=0
    for line in open(f'{TASKS}/{agent}.output'):
        try: d=json.loads(line)
        except Exception: continue
        m=d.get('message')
        if not isinstance(m,dict): continue
        u=m.get('usage')
        if u and m.get('role')=='assistant':
            tot=sum(u.get(k,0) or 0 for k in ('input_tokens','cache_creation_input_tokens','cache_read_input_tokens'))
            if first is None: first=tot
            last=tot+(u.get('output_tokens',0) or 0); out_sum+=u.get('output_tokens',0) or 0; turns+=1
        c=m.get('content')
        if isinstance(c,list):
            for part in c:
                if isinstance(part,dict) and part.get('type')=='tool_use':
                    tools+=1
                    if part.get('name') in ('Agent','Task','SendMessage','Workflow'): spawned+=1
                    blob=json.dumps(part.get('input',{}))
                    for p in re.findall(r'(/(?:private/tmp|tmp|Users|var|etc|usr|opt|home)[^\s"\'\\\)\;\|<>,]*)', blob):
                        q=p.rstrip('.:')
                        if q.startswith(rundir) or q.startswith(alt): continue
                        outside.add(q)
                    if '_private' in blob or '..' in blob and ('../' in blob): outside.add('REL-OR-PRIVATE:'+blob[:160])
    tokens[run]={'final_context':last,'first_input':first,'output_sum':out_sum,'turns':turns,'tool_uses':tools}
    if outside or spawned: flagged.append((run,agent,sorted(outside)[:6],spawned))
json.dump(tokens,open(sys.argv[4],'w'),indent=1,sort_keys=True)
print('runs audited:',len(rows),'| flagged:',len(flagged))
for f in flagged: print(' FLAG',f[0],'| spawned agents:',f[3],'|',f[2])
import statistics as S
for arm in ('source','contract'):
    v=[t for r,t in tokens.items() if r.startswith(arm)]
    print(arm,'n=%d'%len(v),'mean final context %.0f'%S.mean(x['final_context'] for x in v),'mean first input %.0f'%S.mean(x['first_input'] for x in v),'mean output %.0f'%S.mean(x['output_sum'] for x in v),'mean turns %.1f'%S.mean(x['turns'] for x in v))
