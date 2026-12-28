"""Offline. A fake transport only. No real account or appliance required."""
from pathlib import Path
import sys, base64, json
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'Account'))
import flow, cloud
from urllib.parse import parse_qs, urlsplit

def run(action, sid='test', **kwargs):
    return json.loads(flow.step(json.dumps(dict(sid=sid,action=action,**kwargs)).encode()))

def response(data, ok=True):
    raw = data if isinstance(data,bytes) else json.dumps(data).encode()
    return run('response',ok=ok,response=base64.b64encode(raw).decode())

def image():
    x = run('image')
    assert x['kind']=='http' and urlsplit(x['url']).hostname=='account.dji.com'
    r = response(b'fake-image')
    assert r['kind']=='image' and base64.b64decode(r['image'])==b'fake-image'

def login():
    x=run('login', account='test@example.invalid', password='fake+%??',captcha='local')
    assert x['kind']=='http' and x['url'].endswith('/validate_captcha')
    assert 'password' not in parse_qs(x['body'])
    x=response({'code':0,'data':{'captchaTicket':'test'}})
    assert x['url'].endswith('/user_login') and parse_qs(x['body'])['password']==['fake+%??']

image()
login()
x=response({'code':cloud.CODE_TWO_STEP_REQUIRED})
assert x['kind']=='verify'
x=run('verify',account='test@example.invalid',password='fake+%??',otp='000000')
assert x['url'].endswith('/user_login')
x=response({'code':0,'data':{'token':'test-token'}})
assert x['kind']=='http'
assert x['url'].startswith(cloud.HOME_API_HOSTS[0]) and 'body' not in x
x=response({'data':{}})
assert x['url'].startswith(cloud.HOME_API_HOSTS[1])
x=response({'data':{'dy_devices':[{'base_info':{'sn':'00009999','name':'Demo'},
                                  'pair_info':{'pair_key':'a'*32}}]}})
assert x==dict(kind='list',devices=[dict(label='Demo',suffix='9999',value='a'*32)])
assert not flow._sessions
image()
login()
assert response({'code':-1})==dict(kind='denied')
assert not flow._sessions
image()
login()
assert response({'code':cloud.CODE_EMAIL_FREQUENCY_LIMITED})==dict(kind='limited')
assert not flow._sessions
image()
login()
assert run('cancel')['kind']=='closed'
assert not flow._sessions
assert run('response',ok=False)['kind']=='expired'
image()
assert run('login',account='example',password='fake',captcha='local')['kind']=='http'
assert response({'code':524})['kind']=='invalidImage'
assert not flow._sessions
print('PASS: manual image, optional verification, account/device selection, rejection, rate limit, cancellation, cleanup (offline)')
