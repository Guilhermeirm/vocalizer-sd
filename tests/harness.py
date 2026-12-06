"""Suporte aos testes: inicia o modulo com audio simulado, le os eventos do protocolo, injeta falhas no motor.

Variaveis de ambiente:
  VZ_BIN   caminho do binario sd_vocalizer (padrao: ../build/sd_vocalizer)
  VZ_BASE  pasta que contem o driver e a voz (a que tem "Vocalizer Expressive 2 Driver" e "vocalizer-expressive2-voice-...")
"""
import array, glob, os, shutil, signal, subprocess, tempfile, threading, time, unittest

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.environ.get("VZ_BIN", os.path.join(HERE, "..", "build", "sd_vocalizer"))


def find_voice():
    base = os.environ.get("VZ_BASE")
    cands = [base] if base else [os.path.expanduser("~/vocalizer")]
    for b in cands:
        if not b or not os.path.isdir(b):
            continue
        lib = [p for p in glob.glob(os.path.join(b, "**", "vplatform.dll"), recursive=True) if "AMD64" in p]
        com = [p for p in glob.glob(os.path.join(b, "**", "ve2", "common"), recursive=True) if os.path.isdir(p)]
        voc = [p for p in glob.glob(os.path.join(b, "**", "vocalizer-expressive2-voice-*"), recursive=True) if os.path.isdir(p)]
        if lib and com and voc:
            return os.path.dirname(lib[0]), com[0], voc[0]
    return None


VOICE = find_voice()


class ModuleTestCase(unittest.TestCase):
    """Base: pula os testes se nao houver binario ou voz."""
    def setUp(self):
        if not os.path.exists(BIN):
            self.skipTest("binario nao encontrado: %s (rode make)" % BIN)
        if VOICE is None:
            self.skipTest("dados da voz nao encontrados (defina VZ_BASE)")
        self.tmp = tempfile.mkdtemp(prefix="vztest-")
        self.mods = []

    def tearDown(self):
        for m in self.mods:
            m.close()
        # com binarios compilados com sanitizers, qualquer relatorio no stderr (modulo ou motor) reprova o teste
        bad = []
        try:
            with open(os.path.join(self.tmp, "stderr.log"), errors="replace") as f:
                for l in f:
                    if "runtime error" in l or "AddressSanitizer" in l or "ThreadSanitizer" in l or "LeakSanitizer" in l:
                        bad.append(l.strip())
        except OSError:
            pass
        shutil.rmtree(self.tmp, ignore_errors=True)
        if bad:
            self.fail("sanitizer reportou: %s" % bad[:3])

    def start(self, extra="", env=None, voice=True):
        m = Module(self.tmp, extra, env, voice)
        self.mods.append(m)
        m.start()
        return m


class Module:
    def __init__(self, tmp, extra="", env=None, voice=True):
        self.tmp = tmp
        self.conf = os.path.join(tmp, "vocalizer.conf")
        self.logf = os.path.join(tmp, "module.log")
        self.crash = os.path.join(tmp, "crash")
        self.dump = os.path.join(tmp, "audio.pcm")
        lib, com, voc = VOICE
        if not voice:
            voc = "/nonexistent/voice"
        with open(self.conf, "w") as f:
            f.write("LibDir %s\nCommonDir %s\nVoiceDir %s\nLogFile %s\nCrashDir %s\nLogText yes\n%s\n" % (lib, com, voc, self.logf, self.crash, extra))
        self.env = dict(os.environ, VZ_AUDIO="sim", VZ_DUMP=self.dump)
        if env:
            self.env.update(env)
        self.events = []          # (tempo, linha)
        self.lock = threading.Lock()
        self.p = None

    def start(self, timeout=40):
        self.errf = open(os.path.join(self.tmp, "stderr.log"), "wb")
        self.p = subprocess.Popen([BIN, self.conf], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.errf, env=self.env, bufsize=0)
        threading.Thread(target=self._reader, daemon=True).start()
        self.send("INIT\n")
        t, l = self.wait(lambda s: s.startswith("299 ") or s.startswith("399 "), timeout)
        if l is None or l.startswith("399"):
            raise RuntimeError("INIT falhou: %s" % (l,))

    def _reader(self):
        for l in iter(self.p.stdout.readline, b""):
            with self.lock:
                self.events.append((time.time(), l.decode(errors="replace").rstrip()))

    def send(self, s):
        self.p.stdin.write(s.encode())
        self.p.stdin.flush()

    def mark(self):
        with self.lock:
            return len(self.events)

    def wait(self, pred, timeout=10, since=0):
        end = time.time() + timeout
        i = since
        while time.time() < end:
            with self.lock:
                while i < len(self.events):
                    t, l = self.events[i]
                    i += 1
                    if pred(l):
                        return t, l
            time.sleep(0.003)
        return None, None

    def speak(self, text, timeout=30, kind="SPEAK", ssml=True):
        """Envia uma fala e espera o evento final. Devolve dict com tempos em ms e a lista de eventos."""
        since = self.mark()
        body = "<speak>%s</speak>" % text if ssml else text
        t0 = time.time()
        self.send("%s\n%s\n.\n" % (kind, body))
        tb, _ = self.wait(lambda s: s.startswith("701"), timeout, since)
        te, le = self.wait(lambda s: s[:3] in ("702", "703"), timeout, since)
        with self.lock:
            evs = [l for t, l in self.events[since:]]
        return {"begin_ms": None if tb is None else (tb - t0) * 1000, "end_ms": None if te is None else (te - t0) * 1000,
                "final": le[:3] if le else None, "events": evs, "since": since}

    def host_pid(self):
        out = subprocess.run(["pgrep", "-P", str(self.p.pid)], capture_output=True, text=True).stdout.split()
        return int(out[0]) if out else None

    def wait_new_host(self, old, timeout=15):
        end = time.time() + timeout
        while time.time() < end:
            h = self.host_pid()
            if h and h != old:
                return h
            time.sleep(0.05)
        return None

    def wait_log(self, needle, timeout=10):
        end = time.time() + timeout
        while time.time() < end:
            if needle in self.log():
                return True
            time.sleep(0.05)
        return False

    def log(self):
        try:
            with open(self.logf, errors="replace") as f:
                return f.read()
        except OSError:
            return ""

    def reports(self):
        return sorted(glob.glob(os.path.join(self.crash, "crash-2*.txt")))

    def pcm(self):
        try:
            a = array.array("h")
            with open(self.dump, "rb") as f:
                data = f.read()
            a.frombytes(data[: len(data) // 2 * 2])
            return a
        except OSError:
            return array.array("h")

    def audio_seconds(self):
        a = self.pcm()
        return sum(1 for v in a if v) / 22050.0

    def close(self):
        if self.p and self.p.poll() is None:
            try:
                self.send("QUIT\n")
                self.p.wait(3)
            except Exception:
                self.p.kill()
        if self.p:
            subprocess.run(["pkill", "-9", "-P", str(self.p.pid)], capture_output=True)
            for f in (self.p.stdin, self.p.stdout, getattr(self, "errf", None)):
                if f is None:
                    continue
                try:
                    f.close()
                except Exception:
                    pass
