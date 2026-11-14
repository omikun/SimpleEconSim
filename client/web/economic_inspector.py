"""Read-only recordings API; never constructs or advances a simulation."""
import json
from pathlib import Path
import re
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_RECORDINGS = ROOT/'tmp/nation-inspector'
PREFIX = '/api/economic-inspector/'


def read_recording(path, directory=DEFAULT_RECORDINGS):
    """Resolve an indexed run and an optional numeric company or turn identity."""
    root = Path(directory).resolve()
    manifest_path = root/'manifest.json'
    manifest = json.loads(manifest_path.read_text()) if manifest_path.exists() else dict(schema_version=1,runs=[])
    parts = path.removeprefix(PREFIX).split('/')
    if parts == ['index']:
        return manifest
    if len(parts) not in (2,4) or parts[0] != 'runs' or not re.fullmatch(r'[a-zA-Z0-9_-]+',parts[1]):
        raise ValueError('Invalid recording path')
    if parts[1] not in {r['id'] for r in manifest['runs']}:
        raise FileNotFoundError('Recording not found')
    filename = root/parts[1]/'overview.json'
    if len(parts)==4:
        if parts[2] not in ('companies', 'society', 'lineages') or not re.fullmatch(r'[0-9]+',parts[3]):
            raise ValueError('Invalid detail identity')
        filename = root/parts[1]/parts[2]/(parts[3]+'.json')
    if not filename.resolve().is_relative_to(root):
        raise ValueError('Invalid recording path')
    return json.loads(filename.read_text())


def handle_request(handler, path, directory=DEFAULT_RECORDINGS):
    if not path.startswith(PREFIX):
        return False
    try:
        data,status = read_recording(path,directory),200
    except FileNotFoundError:
        data,status = {'error':'Recording not found'},404
    except ValueError as error:
        data,status = {'error':str(error)},400
    body=json.dumps(data,allow_nan=False).encode()
    handler.send_response(status)
    handler.send_header('Content-Type','application/json; charset=utf-8')
    handler.send_header('Cache-Control','no-store')
    handler.send_header('Content-Length',str(len(body)))
    handler.end_headers();handler.wfile.write(body)
    return True


def main():
    import argparse
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--host',default='127.0.0.1')
    p.add_argument('--port',type=int,default=8081)
    p.add_argument('--recordings',type=Path,default=DEFAULT_RECORDINGS)
    args=p.parse_args()
    class Handler(SimpleHTTPRequestHandler):
        def __init__(self,*a,**kw):super().__init__(*a,directory=str(ROOT/'web_client'),**kw)
        def do_GET(self):
            from urllib.parse import urlparse
            if not handle_request(self,urlparse(self.path).path,args.recordings):
                if self.path=='/':self.path='/economic_inspector.html'
                super().do_GET()
    server=ThreadingHTTPServer((args.host,args.port),Handler)
    print(f'Inspector: http://{args.host}:{args.port}/economic_inspector.html',flush=True)
    try:server.serve_forever()
    except KeyboardInterrupt:pass
    finally:server.server_close()


if __name__=='__main__':main()
