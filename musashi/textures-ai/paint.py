"""Repaints pictures with the image generator in program\\, on this PC only.
Work comes as jobs\\<name>.zip: jobs.json (a list of {id, input, prompt, seed, steps, mode, strength, w, h}) and the input
pictures. Results go to results\\<name>_<part>.zip. Nothing else is read, run or sent. Waits while Musashi.exe is running.
Ends when a file "stop" appears, when the window is closed, or after four hours without work."""
import base64, ctypes, io, json, os, subprocess, sys, time, urllib.request, zipfile
here = os.path.dirname(os.path.abspath(__file__)); os.chdir(here)
PORT = 8368; URL = f'http://127.0.0.1:{PORT}/sdcpp/v1/'
for d in ('jobs', 'results', 'done'): os.makedirs(d, exist_ok=True)
log = open('paint.log', 'a', buffering=1)
def say(*a):
    s = time.strftime('%H:%M:%S ') + ' '.join(map(str, a)); print(s, flush=True); log.write(s + '\n')

def call(path, body=None, timeout=60):
    r = urllib.request.Request(URL + path, None if body is None else json.dumps(body).encode(), {'Content-Type': 'application/json'})
    return json.loads(urllib.request.urlopen(r, timeout=timeout).read())

server = None
def start():
    global server
    if server and server.poll() is None: return
    say('starting the generator')
    server = subprocess.Popen([r'program\sd-server.exe', '--diffusion-model', r'models\flux3-image-klein-Q8_0.gguf', '--llm', r'models\Qwen3VL-4B-Instruct-Q8_0.gguf',
        '--vae', r'models\flux2-vae.safetensors', '--listen-ip', '127.0.0.1', '--listen-port', str(PORT), '--cfg-scale', '1.0', '--steps', '16', '--sampling-method', 'euler'] + EXTRA,
        stdout=open('server.log', 'a'), stderr=subprocess.STDOUT)
    for _ in range(300):
        time.sleep(1)
        if server.poll() is not None: raise RuntimeError(f'generator ended, exit {server.returncode}, see server.log')
        try: call('capabilities', timeout=5); say('generator ready'); return
        except Exception: pass
    raise RuntimeError('generator did not answer')

def playing():
    try: return b'Musashi.exe' in subprocess.run(['tasklist', '/fi', 'imagename eq Musashi.exe', '/nh'], capture_output=True).stdout
    except Exception: return False

def paint(j, png, ref=None):
    b = base64.b64encode(png).decode(); mode = j.get('mode', 'ref')
    body = dict(prompt=j['prompt'], width=j['w'], height=j['h'], seed=j.get('seed', 1), batch_count=1, embed_image_metadata=False,
                sample_params=dict(sample_method='euler', sample_steps=j.get('steps', 16), guidance=dict(txt_cfg=1.0)), output_format='png', output_compression=60)
    if 'ref' in mode: body['ref_images'] = [base64.b64encode(ref).decode() if ref else b]
    if 'init' in mode: body['init_image'] = b; body['strength'] = j.get('strength', .75)
    i = call('img_gen', body)['id']
    while True:
        time.sleep(.25); s = call('jobs/' + i)
        if s['status'] == 'completed': return base64.b64decode(s['result']['images'][0]['b64_json'])
        if s['status'] in ('failed', 'cancelled'): raise RuntimeError(str(s.get('error')))

def batch(name):
    src = zipfile.ZipFile(f'jobs/{name}.zip'); jobs = json.loads(src.read('jobs.json')); part = 0; out = None; n = 0; t0 = opened = time.time()
    have = set()
    for f in os.listdir('results'):
        if f.startswith(name + '_') and f.endswith('.zip'):
            part = max(part, int(f[:-4].rsplit('_', 1)[1]) + 1)
            have |= {x[:-4] for x in zipfile.ZipFile('results/' + f).namelist()}
    jobs = [j for j in jobs if j['id'] not in have]; say(name, len(jobs), 'pictures')
    def close():
        nonlocal out, part
        if out: out.close(); os.replace('results/now.tmp', f'results/{name}_{part:03d}.zip'); part += 1; out = None
    for k, j in enumerate(jobs):
        if os.path.exists('stop'): break
        while playing(): time.sleep(5)
        for attempt in (0, 1, 2):
            try:
                start(); t = time.time(); r = paint(j, src.read(j['input']), src.read(j['ref']) if 'ref' in j else None); break
            except Exception as e:
                say('  ', j['id'], 'failed:', str(e)[:200]); r = None
                if attempt == 1 and server: server.kill(); server.wait()
        if r is None: continue
        if out is None: out = zipfile.ZipFile('results/now.tmp', 'w', zipfile.ZIP_STORED); n = 0; opened = time.time()
        out.writestr(j['id'] + '.png', r); n += len(r)
        say(f"{name} {k + 1}/{len(jobs)} {j['id']} {time.time() - t:.1f} s")
        if n > 150 << 20 or time.time() - opened > 180: close()
    close()
    src.close()
    if not os.path.exists('stop'): os.replace(f'jobs/{name}.zip', f'done/{name}.zip'); say(name, 'finished in', round((time.time() - t0) / 60, 1), 'min')

EXTRA = open('options.txt').read().split() if os.path.exists('options.txt') else []
if os.path.exists('stop'): os.remove('stop')
try: ctypes.windll.kernel32.SetThreadExecutionState(0x80000001)  # the PC does not go to sleep while this window is open
except Exception: pass
say('painter started'); idle = time.time()
try:
    while not os.path.exists('stop') and time.time() - idle < 4 * 3600:
        todo = sorted(f[:-4] for f in os.listdir('jobs') if f.endswith('.zip'))
        if todo:
            try: batch(todo[0])
            except (zipfile.BadZipFile, OSError) as e: say(todo[0], 'not readable yet', e); time.sleep(5)
            idle = time.time()
        else: time.sleep(2)
except BaseException as e: say('ended:', repr(e))
finally:
    if server and server.poll() is None: server.kill()
    say('painter ended')
