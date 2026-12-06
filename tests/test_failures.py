"""Fase 0: o usuario nunca pode ficar mudo, e um motor com problema nunca pode congelar o servidor."""
import glob, os, shutil, signal, time, unittest
from harness import ModuleTestCase

LONG = "Este é um texto bem longo para que a fala dure vários segundos e dê tempo de provocar uma falha no meio dela. " * 3
HAVE_ESPEAK = shutil.which("espeak-ng") is not None


class TestCrash(ModuleTestCase):
    def test_crash_while_idle_recovers(self):
        m = self.start()
        self.assertEqual(m.speak("Primeira fala.")["final"], "702")
        old = m.host_pid()
        self.assertIsNotNone(old)
        since = m.mark()
        os.kill(old, signal.SIGSEGV)
        self.assertTrue(m.wait_log("PROCESSO DO MOTOR FALHOU", 5), "o modulo nao percebeu a queda")
        new = m.wait_new_host(old, 10)
        self.assertIsNotNone(new, "o motor nao foi reiniciado")
        with m.lock:
            spont = [l for t, l in m.events[since:]]
        self.assertEqual(spont, [], "a queda gerou eventos espontaneos para o servidor: %s" % spont)
        self.assertEqual(m.speak("Voltou.")["final"], "702")
        reps = m.reports()
        self.assertTrue(reps, "nenhum relatorio de falha gravado")
        with open(reps[-1], errors="replace") as f:
            txt = f.read()
        self.assertIn("sinal 11", txt)
        self.assertIn("gravador de voo", txt)

    def test_crash_mid_speech_ends_the_message(self):
        m = self.start()
        since = m.mark()
        m.send("SPEAK\n<speak>%s</speak>\n.\n" % LONG)
        m.wait(lambda s: s.startswith("701"), 5, since)
        time.sleep(0.4)
        os.kill(m.host_pid(), signal.SIGKILL)
        t, l = m.wait(lambda s: s[:3] in ("702", "703"), 15, since)
        self.assertIsNotNone(l, "a fala ficou sem evento final depois da queda do motor")
        with m.lock:
            finals = [x for t, x in m.events[since:] if x[:3] in ("702", "703")]
        self.assertEqual(len(finals), 1, finals)
        self.assertEqual(m.speak("Depois da queda.", 30)["final"], "702")

    def test_repeated_crashes_open_the_breaker_and_still_speak(self):
        m = self.start("RestartMax 2\nRestartWindowS 60\n")
        for i in range(3):
            hp = m.wait_new_host(-1, 10) if i else m.host_pid()
            self.assertIsNotNone(hp)
            os.kill(hp, signal.SIGKILL)
            self.assertTrue(m.wait_log("PROCESSO DO MOTOR FALHOU", 5) or i > 0)
            time.sleep(0.5)
        self.assertTrue(m.wait_log("DISJUNTOR", 10), "o disjuntor nao abriu")
        self.assertIsNone(m.host_pid(), "o motor foi reiniciado mesmo com o disjuntor aberto")
        r = m.speak("Ainda estou falando com a voz de reserva.")
        self.assertEqual(r["final"], "702")
        self.assertGreater(m.audio_seconds(), 0.3, "nenhum audio durante o disjuntor aberto")
        m.send("LIST VOICES\n")
        self.assertIsNotNone(m.wait(lambda s: s.startswith("200 OK VOICE LIST SENT"), 3)[1])


class TestHang(ModuleTestCase):
    def test_frozen_while_idle_is_detected(self):
        m = self.start()
        m.speak("Aquecendo.")
        old = m.host_pid()
        os.kill(old, signal.SIGSTOP)
        self.assertTrue(m.wait_log("PROCESSO DO MOTOR FALHOU", 8), "o vigia nao detectou o motor congelado")
        self.assertIsNotNone(m.wait_new_host(old, 10), "o motor congelado nao foi substituido")
        self.assertEqual(m.speak("Ja voltou.")["final"], "702")

    def test_dead_host_with_pending_ping_does_not_kill_the_new_host(self):
        """Regressao: um PING sem resposta do motor morto nao pode condenar o motor novo (visto no computador do usuario)."""
        m = self.start()
        m.speak("Aquecendo.")
        old = m.host_pid()
        os.kill(old, signal.SIGSTOP)          # o motor para de responder; o PING de ociosidade fica pendente
        time.sleep(0.6)
        os.kill(old, signal.SIGKILL)          # e morre antes de o prazo do PING vencer
        new = m.wait_new_host(old, 10)
        self.assertIsNotNone(new, "o motor nao foi reiniciado")
        time.sleep(4.0)                       # passa o prazo velho do PING
        self.assertEqual(m.host_pid(), new, "o motor novo foi morto por causa do PING do motor antigo")
        self.assertEqual(len(m.reports()), 1, "apareceu mais de um relatorio de queda: %s" % m.reports())
        self.assertEqual(m.speak("Segue funcionando.")["final"], "702")

    def test_frozen_mid_speech_does_not_freeze_the_protocol(self):
        m = self.start("HostStallMs 1500\n")
        since = m.mark()
        m.send("SPEAK\n<speak>%s</speak>\n.\n" % LONG)
        m.wait(lambda s: s.startswith("701"), 5, since)
        time.sleep(0.3)
        old = m.host_pid()
        os.kill(old, signal.SIGSTOP)
        time.sleep(0.2)
        # o protocolo continua respondendo normalmente enquanto o motor esta congelado
        t0 = time.time()
        m.send("LIST VOICES\n")
        self.assertIsNotNone(m.wait(lambda s: s.startswith("200 OK VOICE LIST SENT"), 2)[1])
        self.assertLess(time.time() - t0, 0.2)
        # um STOP durante o congelamento e atendido na hora
        s2 = m.mark(); t1 = time.time(); m.send("STOP\n")
        t, l = m.wait(lambda s: s[:3] in ("702", "703"), 2, s2)
        self.assertIsNotNone(l, "o STOP nao foi atendido com o motor congelado")
        self.assertLess((t - t1) * 1000, 100)
        self.assertTrue(m.wait_log("PROCESSO DO MOTOR FALHOU", 10))
        self.assertIsNotNone(m.wait_new_host(old, 10))
        self.assertEqual(m.speak("Normal de novo.")["final"], "702")


class TestStartupFailure(ModuleTestCase):
    def test_bad_voice_dir_still_loads_and_speaks(self):
        m = self.start(voice=False)           # INIT precisa dar certo mesmo sem o motor
        self.assertTrue(m.wait_log("o motor nao iniciou", 10))
        r = m.speak("Mesmo assim eu falo.")
        self.assertEqual(r["final"], "702")
        self.assertGreater(m.audio_seconds(), 0.3)
        self.assertTrue(m.reports(), "sem relatorio da falha de inicializacao")


@unittest.skipUnless(HAVE_ESPEAK, "espeak-ng nao instalado")
class TestFallbackVoice(ModuleTestCase):
    def test_fallback_is_real_speech_not_just_beeps(self):
        m = self.start(voice=False)
        m.wait_log("o motor nao iniciou", 10)
        r = m.speak("Este é um teste da voz de reserva do módulo.")
        self.assertEqual(r["final"], "702")
        self.assertGreater(m.audio_seconds(), 1.5, "a voz de reserva deveria falar a frase inteira")

    def test_fallback_marks_arrive_before_end(self):
        m = self.start(voice=False)
        m.wait_log("o motor nao iniciou", 10)
        r = m.speak('<mark name="a"/>Primeiro. <mark name="b"/>Segundo.')
        ev = r["events"]
        self.assertIn("700-a", ev); self.assertIn("700-b", ev)
        self.assertLess(ev.index("700-b"), ev.index("702 END"))


class TestLifecycle(ModuleTestCase):
    @staticmethod
    def _alive(pid):
        try:
            with open("/proc/%d/stat" % pid) as f:
                return "Z" not in f.read().split(")")[-1][:3]
        except OSError:
            return False

    def test_host_dies_with_the_front(self):
        m = self.start()
        hp = m.host_pid(); self.assertIsNotNone(hp)
        os.kill(m.p.pid, signal.SIGKILL)
        end = time.time() + 5
        while time.time() < end and self._alive(hp):
            time.sleep(0.05)
        self.assertFalse(self._alive(hp), "o processo do motor ficou orfao depois que o modulo morreu")

    def test_quit_ends_both_processes(self):
        m = self.start()
        hp = m.host_pid()
        m.send("QUIT\n"); self.assertIsNotNone(m.wait(lambda s: s.startswith("210"), 3)[1])
        m.p.wait(5)
        end = time.time() + 3
        while time.time() < end and self._alive(hp):
            time.sleep(0.05)
        self.assertFalse(self._alive(hp))

    def test_sigusr1_dumps_the_flight_recorder(self):
        m = self.start()
        m.speak("Algo para o gravador de voo registrar.")
        os.kill(m.p.pid, signal.SIGUSR1)
        end = time.time() + 3; found = []
        while time.time() < end and not found:
            found = glob.glob(os.path.join(m.crash, "flight-recorder-*.txt")); time.sleep(0.05)
        self.assertTrue(found)
        with open(found[0], errors="replace") as f:
            txt = f.read()
        self.assertIn("gravador de voo", txt); self.assertIn("BEGIN", txt)


if __name__ == "__main__":
    unittest.main(verbosity=2)
