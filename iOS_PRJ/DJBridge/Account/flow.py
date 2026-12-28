"""Use the vendored community client's public methods for one interactive login."""
import base64
import json
import aiohttp
import cloud
import gc

class Flow:
    def __init__(self):
        self.client = cloud.DjiCloudClient(aiohttp.ClientSession())
        self.operation = None
        self.nonce = self.ticket = None

    async def run(self, inp):
        if inp['action'] == 'image':
            self.nonce, image = await self.client.get_image_captcha()
            return dict(kind='image', image=base64.b64encode(image).decode())
        if inp['action'] == 'login':
            try:
                self.ticket = await self.client.exchange_image_captcha(self.nonce, inp['captcha'])
            except cloud.DjiAuthError:
                return dict(kind='invalidImage')
        elif inp['action'] != 'verify' or not self.ticket:
            return dict(kind='expired')
        token = await self.client.login(inp['account'], inp['password'], self.ticket,
                                        email_code=inp.get('otp') or None)
        inp.clear()
        devices = await self.client.list_devices(token)
        return dict(kind='list',devices=[
            dict(label=''.join(c for c in str(d.name) if c.isprintable())[:44],
                 suffix=''.join(c for c in str(d.sn) if c.isalnum())[-4:],
                 value=d.pair_key)
            for d in devices if isinstance(d.pair_key,str)])

_sessions = {}

def drop(sid):
    f = _sessions.pop(sid,None)
    if f and f.operation:
        f.operation.close()

def advance(sid, inp):
    action = inp['action']
    if action == 'cancel':
        drop(sid)
        return dict(kind='closed')
    if action == 'image':
        drop(sid)
        _sessions[sid] = Flow()
    f = _sessions.get(sid)
    if not f:
        return dict(kind='expired')
    try:
        if action=='response':
            return f.operation.send(inp)
        if f.operation:
            raise ValueError()
        f.operation = f.run(inp)
        return f.operation.send(None)
    except StopIteration as done:
        f.operation = None
        result = done.value
        if result['kind'] != 'image':
            drop(sid)
        return result
    except cloud.DjiTwoFactorRequired:
        f.operation = None
        if action=='response' and f.ticket:
            return dict(kind='verify')
    except cloud.DjiRateLimited:
        drop(sid)
        return dict(kind='limited')
    except cloud.DjiAuthError:
        drop(sid)
        return dict(kind='denied')
    except Exception:
        pass
    drop(sid)
    return dict(kind='network')

def step(raw):
    inp=json.loads(raw)
    result=advance(inp.pop('sid'),inp)
    if result['kind']!='http':
        gc.collect()
    return json.dumps(result,separators=(',',':')).encode()
