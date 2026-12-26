from pathlib import Path
import subprocess, threading, http.server, urllib.parse

class Mock(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        q = urllib.parse.parse_qs(self.path.split('?')[1])
        freq = int(q['freq'][0])
        tid = mapping[int(q['src'][0])-1].get(freq)
        self.send_response(200)
        self.end_headers()
        if not tid:
            return
        pat = bytes.fromhex("00 b0 0d") + tid.to_bytes(2,'big') + bytes.fromhex("c1 00 00 00 01 e1 00")
        crc = 0xffffffff
        for b in pat:
            crc ^= b << 24
            for _ in range(8):
                crc = ((crc << 1) ^ (0x04c11db7 if crc >> 31 else 0)) & 0xffffffff
        pat += (crc ^ (freq == corrupt)).to_bytes(4,'big')
        self.wfile.write(b''.join((bytes([71,64,0,16+i,0])+pat).ljust(188,b'\xff') for i in range(5)))

with http.server.HTTPServer(('127.0.0.1',0),Mock) as server:
    src = Path(__file__).with_name('diseqc-test.c').read_text().replace('htons(8080)', f'htons({server.server_port})')
    src = src.replace('fopen("/proc/axe_sec", "r")', 'fmemopen("x mode=direct lock=1 rc=0 failed_steps=00000", 44, "r")')
    src = src.replace('usleep(500000)','(void)0').replace(', 4000)',', 0)').replace('2400000; round++','2400000 && round < 2; round++')
    subprocess.run(['cc','-Wall','-Werror','-O2','-x','c','-','-o','out/diseqc-mock'], input=src,text=True,check=True)
    threading.Thread(target=server.serve_forever,daemon=True).start()
    a = {11493:1019,11347:1010,12480:33,12188:1089}
    b = {11258:300,10992:12400,12558:9200,11900:5900}
    for mapping, corrupt, expected in [([a,b],0,'PASS 16/16'),([b,a],0,'PASS 16/16'),([a,b],11900,'INCOMPLETE 14/16'),([{},{}],0,'INCOMPLETE 0/16')]:
        r = subprocess.run(['out/diseqc-mock'], capture_output=True,text=True,timeout=10)
        print(r.stdout.splitlines()[-1])
        assert r.stdout.strip().endswith(expected) and r.returncode == int('INCOMPLETE' in expected),r.stdout[:400]
