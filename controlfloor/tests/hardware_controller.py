#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Controller inventory + real coordinator/HTTP/input adapter; no real HID input."""
import asyncio, json, pathlib, socket, sys, tempfile
from aiohttp import web, ClientSession, TCPConnector

async def main(binary):
    # macOS does not bind arbitrary 127/8 aliases without interface changes.
    # Select an existing local address; this UDP connect only consults routing.
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as route:
        route.connect(('192.0.2.1',9));second_ip=route.getsockname()[0]
    assert second_ip != '127.0.0.1'
    devices={}; shortcut_mode={}
    calls=[]; bindings={}; receivers={}; tasks=[]; replies=[]; errors=[]
    p=None; base=''; clients={}
    def device(id,ip='',ready=False):
        return dict(id=id,provider='macos-bluetooth' if id=='ble-A' else 'usb',
            online=True,bound=bool(ip),ip=ip,ready=ready,calibrated=ready,calibrating=False,phase='Ready' if ready else 'Unpaired',
            error='',buttons=0,logicalWidth=390,logicalHeight=844,capabilities={'consumerKeys':False,'mouseButtons':8},
            settings={'profiles':[{'width':375,'height':667},{'width':390,'height':844}]})
    devices['ble-A']=device('ble-A','127.0.0.1',True)
    devices['usb-B']=device('usb-B')
    async def event(kind,id,**message):
        p.stdin.write((json.dumps(dict(type=kind,worker=id,peer=receivers[id]['ip'],message=message))+'\n').encode())
        await p.stdin.drain()
    async def snapshot(r):
        return web.json_response(dict(provider='usb-controller',apiVersion=2,devices=list(devices.values())))
    async def single(r):
        d=devices.get(r.query.get('device'))
        return web.json_response(d if d else {'error':'missing'},status=200 if d else 404)
    async def fetch_about(ip,mode):
        try:
            client=clients[ip]
            async with client.get(base+'/shortcuts/next') as r:
                command=await r.json();assert r.status==200
            assert command['command'] in ('prefs-general-about','version'),command
            if mode=='fetch-only':return
            async with client.post(base+'/shortcuts/report',json={**command,'status':'ok','protocolVersion':2,'shortcutVersion':'fixture'}) as r:
                assert r.status==200,await r.text()
        except Exception as e:errors.append(e)
    async def post(r):
        body=await r.json();action=r.match_info['action'];calls.append((action,body))
        d=devices[body['device']]
        assert d['bound'] and d['ready'] and not d['calibrating'],(action,body,d)
        if action=='clickMouseButton':
            assert body['button'] in (1,3) and set(body)=={'device','button'},body
            if body['button']==3:
                mode=shortcut_mode.get(d['id'],'normal')
                if mode=='failure':return web.json_response({'error':'fixture input failure'},status=503)
                if mode!='silent':tasks.append(asyncio.create_task(fetch_about(d['ip'],mode)))
        elif action=='keyboard/shortcut':assert body['id'] in ('home','controlCenter','appSwitcher'),body
        elif action=='keyboard/press':assert body['keys'] in (['Backspace'],['Home'],['VolumeUp'],['Fn','KeyC']),body
        elif action=='mouseDown':d['buttons']=1
        elif action=='mouseUp':d['buttons']=0
        elif action not in ('mouseMove','keyboard/text'):raise AssertionError(action)
        return web.json_response({'ok':True,'submitted':True,'device':d['id']})
    async def capabilities(r):
        assert r.query['device'] in devices
        return web.json_response({'revision':'v2-fixture','keys':[
            {'name':name,'kind':'function','supported':True} for name in ['Home','VolumeUp','VolumeDown']],
            'shortcuts':[{'id':name,'steps':[{'keys':[] }],'supported':True} for name in ['home','controlCenter','appSwitcher']]})
    app=web.Application();app.router.add_get('/keyboard/capabilities',capabilities);app.router.add_get('/devices',snapshot);app.router.add_get('/deviceStatus',single);app.router.add_post('/{action:.*}',post)
    runner=web.AppRunner(app);await runner.setup();site=web.TCPSite(runner,'127.0.0.1',0);await site.start()
    helper='http://127.0.0.1:'+str(site._server.sockets[0].getsockname()[1])
    async def outputs():
        while line:=await p.stdout.readline():
            msg=json.loads(line);v=msg['message'];id=msg['worker']
            if v.get('type')=='binding':bindings[id]=v
            elif v.get('type')=='revoke':bindings.pop(id,None)
            elif v.get('type')=='input-result':replies.append(v)
    async def statuses():
        while True:
            for id,r in list(receivers.items()):
                b=bindings.get(id,{})
                await event('message',id,type='status',connection=1,connected=r['connected'],token=b.get('token',''),
                    ready=b.get('about',False),identity={'keyboardId':b.get('token',''),'serialNumber':'SERIAL'+id,'modelName':'iPhone SE','name':id},
                    providerConnected=b.get('admit',False))
            await asyncio.sleep(.1)
    async def wait(predicate,label,seconds=14):
        deadline=asyncio.get_running_loop().time()+seconds
        while asyncio.get_running_loop().time()<deadline:
            if errors:raise errors[0]
            v=await state()
            if predicate(v):return v
            await asyncio.sleep(.05)
        raise AssertionError((label,await state(),calls,bindings))
    async def state():
        async with clients['127.0.0.1'].get(base+'/api/keyboards') as r:return await r.json()
    def row(s,id):return next(x for x in s['keyboards'] if x['id']==id)
    async def connect(id,ip):
        receivers[id]={'ip':ip,'connected':True};await event('starting',id)
    async def input_command(id,action,tag,**args):
        b=bindings[id]
        await event('message',id,type='input',connection=1,token=b['token'],request={'action':action,'tag':tag,'args':args},args=args)
        await wait(lambda s:any(x['request'].get('tag')==tag for x in replies),tag)
        v=next(x for x in replies if x['request'].get('tag')==tag);assert not v['error'],v
    with tempfile.TemporaryDirectory(prefix='uxplay-controller-') as directory:
        with socket.socket() as sock:sock.bind(('127.0.0.1',0));port=sock.getsockname()[1]
        log=open(pathlib.Path(directory)/'stderr','wb')
        p=await asyncio.create_subprocess_exec(binary,helper,directory,str(port),stdin=asyncio.subprocess.PIPE,stdout=asyncio.subprocess.PIPE,stderr=log)
        first=json.loads(await asyncio.wait_for(p.stdout.readline(),8));base='http://127.0.0.1:'+str(first['port'])
        for ip in ['127.0.0.1',second_ip]:
            clients[ip]=ClientSession(connector=TCPConnector(local_addr=(ip,0)))
        reader=asyncio.create_task(outputs());ticker=asyncio.create_task(statuses())
        try:
            s=await wait(lambda s:len(s['keyboards'])==2 and row(s,'ble-A')['inputReady'],'inventory ready')
            assert row(s,'ble-A')['ip']=='127.0.0.1' and row(s,'usb-B')['ip']==''
            await asyncio.sleep(1.2);assert not calls,'No AirPlay yet: must not send startup keys'
            # The driver owns discovery. Unknown shortcut callers receive no token prompt.
            async with clients[second_ip].get(base+'/shortcuts/next') as r:assert (await r.json())['command']=='ping'
            await connect('A','127.0.0.1') # IP first.
            await wait(lambda s:row(s,'ble-A')['providerConnected'],'IP-first admission')
            assert [a for a,b in calls if b['device']=='ble-A']==['clickMouseButton','keyboard/shortcut'],calls
            await input_command('A','runShortcut','shortcut',command='version')
            await input_command('A','clickMouseButton','explicit-click',button=1)
            assert bindings['A']['input']['logicalWidthPortrait']==390
            assert bindings['A']['input']['logicalHeightPortrait']==844
            await input_command('A','mouseDown','down',x=100,y=200)
            await input_command('A','mouseMove','move',x=120,y=220)
            await input_command('A','mouseUp','up')
            await input_command('A','typeText','text',text='Hello')
            await input_command('A','typeSpecialKey','backspace',key='Backspace')
            await input_command('A','simulateHomeButton','home')
            await input_command('A','simulateVolumeUpButton','volume')
            await input_command('A','showControlCenter','control-center')
            await input_command('A','showAppSwitcher','app-switcher')
            await input_command('A','pressKeyChord','fn-chord',keys=['Fn','KeyC'])
            assert not next(x for x in replies if x['request']['tag']=='up')['value']['mouse']['down']
            await connect('B',second_ip) # AirPlay first.
            await wait(lambda s:any(x['worker']=='B' for x in s['unpairedAirplay']),'unpaired video')
            devices['usb-B'].update(bound=True,ip=second_ip,ready=True,calibrated=False,calibrating=False)
            await wait(lambda s:row(s,'usb-B')['ip']==second_ip,'controller IP during calibration')
            await asyncio.sleep(1.2);assert not any(b['device']=='usb-B' for a,b in calls)
            devices['usb-B'].update(ready=False,calibrated=True,calibrating=False,phase='Finalizing')
            await asyncio.sleep(1.2);assert not any(b['device']=='usb-B' for a,b in calls)
            devices['usb-B'].update(ready=True,calibrated=True,calibrating=False,phase='Ready')
            await wait(lambda s:row(s,'usb-B')['providerConnected'],'AirPlay-first admission')
            assert [a for a,b in calls if b['device']=='usb-B']==['clickMouseButton','keyboard/shortcut']
            assert not row(await state(),'usb-B')['actions']['calibrate']
            # Pause UxPlay without changing the controller's binding or touching its HID.
            s=await state();count=len(calls)
            async with clients['127.0.0.1'].post(base+'/api/keyboards/control',headers={'X-UxPlay-Token':s['mutationToken']},json={'id':'usb-B','action':'settings','autoConnect':False}) as r:assert r.status==202
            await wait(lambda s:not row(s,'usb-B')['providerConnected'],'pause')
            assert row(await state(),'usb-B')['ip']==second_ip
            await asyncio.sleep(1.2);assert len(calls)==count
            # An explicit manual attempt must also survive waiting for AirPlay,
            # even while automatic attempts are disabled.
            receivers['B']['connected']=False
            await asyncio.sleep(.3)
            s=await state()
            async with clients['127.0.0.1'].post(base+'/api/keyboards/control',headers={'X-UxPlay-Token':s['mutationToken']},json={'id':'usb-B','action':'pair'}) as r:assert r.status==202
            await wait(lambda s:row(s,'usb-B')['phase']=='paired','manual wait for AirPlay')
            await connect('B',second_ip)
            await wait(lambda s:row(s,'usb-B')['providerConnected'],'manual AirPlay reconnect')
            assert not row(await state(),'usb-B')['autoConnect']
            # IP ownership conflict revokes the existing worker and never picks a winner.
            devices['usb-B']['ip']='127.0.0.1'
            await wait(lambda s:all(not r['ip'] for r in s['keyboards']),'duplicate IP rejection')
            assert not bindings.get('A',{}).get('admit',False)
            devices['usb-B'].update(bound=False,ip='',ready=False)
            await wait(lambda s:row(s,'ble-A')['providerConnected'],'rediscover after conflict')
            # Removal clears the live binding; stale saved IP cannot authorize admission.
            del devices['ble-A']
            await wait(lambda s:not row(s,'ble-A')['present'] and not row(s,'ble-A')['ip'] and not row(s,'ble-A')['providerConnected'],'removed controller')
            # No shortcut fetch: admit with an ephemeral IP identity and no OCR/Home.
            shortcut_mode['ble-A']='silent';devices['ble-A']=device('ble-A','127.0.0.1',True)
            before=len(calls)
            s=await wait(lambda s:row(s,'ble-A')['unconfigured'] and row(s,'ble-A')['providerConnected'],'unconfigured admission',20)
            assert row(s,'ble-A')['ephemeralID']=='unconfigured-127.0.0.1' and row(s,'ble-A')['identity']=={}
            assert not bindings['A']['about']
            assert [a for a,b in calls[before:] if b['device']=='ble-A']==['clickMouseButton']
            await input_command('A','typeText','unconfigured-text',text='Setup')
            async with clients['127.0.0.1'].get(base+'/shortcuts/next') as r:assert (await r.json())['command']=='ping'
            # Re-identification after setup transitions from ephemeral to real identity.
            async def identify(mode):
                shortcut_mode['ble-A']=mode;s=await state()
                async with clients['127.0.0.1'].post(base+'/api/keyboards/control',headers={'X-UxPlay-Token':s['mutationToken']},json={'id':'ble-A','action':'pair'}) as r:assert r.status==202
            await identify('normal')
            await wait(lambda s:not row(s,'ble-A')['unconfigured'] and row(s,'ble-A')['providerConnected'] and row(s,'ble-A')['phase']=='live','configured upgrade')
            # A fetched command with no report is a broken shortcut, not an absent one.
            await identify('fetch-only')
            await wait(lambda s:row(s,'ble-A')['phase']=='failed','fetched shortcut timeout',18)
            assert not row(await state(),'ble-A')['unconfigured']
            await identify('failure')
            await wait(lambda s:row(s,'ble-A')['phase']=='failed','input failure')
            assert not row(await state(),'ble-A')['unconfigured']
            assert not any(a in ('runShortcut','typeSpecialKey','type','pressKeyChord','executeKeyboardShortcut') for a,b in calls),calls
            print('PASS API v2 keyboard/function/recipe routing, Mouse 3, independent calibrated/ready gates, ephemeral fallback, failed/fetched shortcut exclusion and configured upgrade')
            print('PASS controller IP-first/AirPlay-first, readiness gate, About/Home/admission, input routes and geometry, pause, duplicate IP, revocation and rediscovery; no UxPlay calibration/replay/token typing')
        finally:
            ticker.cancel();await asyncio.gather(ticker,return_exceptions=True)
            p.stdin.write(b'{"type":"quit"}\n');await p.stdin.drain()
            await asyncio.wait_for(p.wait(),10);await reader
            await asyncio.gather(*tasks,return_exceptions=True)
            for client in clients.values():await client.close()
            log.close()
            if p.returncode:print((pathlib.Path(directory)/'stderr').read_text())
    await runner.cleanup()

asyncio.run(main(str(pathlib.Path(sys.argv[1]).resolve())))
