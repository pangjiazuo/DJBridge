"""Small transport interface for the bundled cloud client. No I/O in Python."""
import base64
import json
from urllib.parse import urlencode

class ClientError(Exception):
    pass

class ClientTimeout:
    def __init__(self, *, total):
        self.total = total

class Request:
    def __init__(self, url, headers, timeout, data=None):
        self.packet = dict(url=url, headers=headers)
        if data is not None:
            self.packet['body'] = urlencode(data)

    def __await__(self):
        self.packet['kind'] = 'http'
        reply = yield self.packet
        if reply.get('ok') is not True:
            raise ClientError()
        self.raw = base64.b64decode(reply['response'], validate=True)
        return self

    async def __aenter__(self):
        return await self

    async def __aexit__(self, *args):
        return False

    def raise_for_status(self):
        # URLSession has already enforced HTTP 200.
        pass

    async def read(self):
        return self.raw

    async def json(self, **kwargs):
        return json.loads(self.raw)

class ClientSession:
    post = staticmethod(Request)
    get = staticmethod(Request)
