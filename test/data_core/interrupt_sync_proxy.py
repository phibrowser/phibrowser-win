"""Synthetic authenticated transport witness; drop one accepted Commit response.
Never decodes ciphertext or logs credentials. Private service, loopback listener,
exact synthetic bearer and known endpoints only. Not a production transport.
"""
import base64,hashlib,http.client,http.server,ipaddress,json,re,threading

def contents(data):
 at=0;found=None
 def varint():
  nonlocal at
  value=0
  for shift in range(0,70,7):
   if at>=len(data):raise ValueError('truncated protobuf')
   b=data[at];at+=1;value|=(b&127)<<shift
   if b<128:return value
  raise ValueError('invalid protobuf')
 while at<len(data):
  tag=varint();field,wire=tag>>3,tag&7
  if not field:raise ValueError('invalid field')
  if wire==0:
   value=varint()
   if field==3:
    if found is not None:raise ValueError('duplicate contents')
    found=value
  elif wire==2:
   size=varint();at+=size
  elif wire==1:at+=8
  elif wire==5:at+=4
  else:raise ValueError('unsupported field')
  if at>len(data):raise ValueError('truncated field')
 if found not in (1,2):raise ValueError('unknown contents')
 return found

class InterruptedSync:
 def __init__(self,address,token,crash):
  assert ipaddress.ip_address(address).is_private
  claims=json.loads(base64.urlsafe_b64decode(token.split('.')[1]+'==='))
  assert claims['sub']=='synthetic|user' and claims['iss']=='https://migration.invalid/'
  self.records=[];self.accepted=threading.Event();self.crashed=threading.Event();self.armed=True;self.error=None
  owner=self
  class Handler(http.server.BaseHTTPRequestHandler):
   def log_message(self,*args):pass
   def do_GET(self):self.forward()
   def do_POST(self):self.forward()
   def forward(self):
    if self.headers.get('Authorization')!='Bearer '+token:self.send_error(401);return
    command=self.path=='/chromium-sync/phi/command/?client_id=qqj_9wO1CyKX9PbhNQj3JA'
    key=self.path in ('/keys/v1/account','/keys/v1/devices','/keys/v1/devices/qqj_9wO1CyKX9PbhNQj3JA/envelope','/keys/v1/profiles') or bool(re.fullmatch(r'/keys/v1/(profiles|domains)/[A-Za-z0-9_-]{1,128}',self.path))
    if not ((self.command=='POST' and command) or (self.command=='GET' and key)):
     self.send_error(503);return
    try:
     size=int(self.headers.get('Content-Length','0'))
     if size<0 or size>16*1024*1024:raise ValueError('oversized body')
     body=self.rfile.read(size)
     if len(body)!=size:raise ValueError('incomplete body')
     kind=contents(body) if command else None
     conn=http.client.HTTPConnection(address,8080,timeout=20)
     headers={'Authorization':'Bearer '+token,'Content-Type':self.headers.get('Content-Type','application/octet-stream')}
     conn.request(self.command,self.path,body,headers);reply=conn.getresponse();data=reply.read(16*1024*1024+1)
     if len(data)>16*1024*1024:raise ValueError('oversized response')
     record={'kind':kind,'status':reply.status,'request_sha256':hashlib.sha256(body).hexdigest(),'response_sha256':hashlib.sha256(data).hexdigest()}
     owner.records.append(record)
     if kind==1 and reply.status==200 and owner.armed:
      owner.armed=False;owner.accepted.set();crash();owner.crashed.set();self.close_connection=True;conn.close();return
     self.send_response(reply.status)
     for name in ('Content-Type','Date'):
      if reply.getheader(name):self.send_header(name,reply.getheader(name))
     self.send_header('Content-Length',str(len(data)));self.end_headers();self.wfile.write(data);conn.close()
    except (BrokenPipeError,ConnectionResetError):pass
    except Exception as e:
     owner.error=type(e).__name__;self.close_connection=True
  self.server=http.server.ThreadingHTTPServer(('127.0.0.1',0),Handler)
  self.thread=threading.Thread(target=self.server.serve_forever,daemon=True)
 def start(self):self.thread.start();return self.server.server_address[1]
 def close(self):self.server.shutdown();self.server.server_close();self.thread.join()
