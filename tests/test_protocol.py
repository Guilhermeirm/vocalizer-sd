"""Comportamento do modulo visto pelo Speech Dispatcher: protocolo, eventos, marcas, parada, adocao, volume, velocidade."""
import os, time, unittest
from harness import ModuleTestCase


class TestProtocol(ModuleTestCase):
    def test_init_voice_list_and_unknown_command(self):
        m = self.start()
        m.send("LIST VOICES\n")
        t, l = m.wait(lambda s: s.startswith("200-"), 3)
        self.assertIsNotNone(l); self.assertIn("pt-BR", l)
        m.send("LIST VOICES en\n")
        self.assertIsNotNone(m.wait(lambda s: s.startswith("304"), 3)[1])
        m.send("BOGUS\n")
        self.assertIsNotNone(m.wait(lambda s: s.startswith("300"), 3)[1])
        m.send("SET\nrate=abc\nfoo\n.\n")
        self.assertIsNotNone(m.wait(lambda s: s.startswith("302") or s.startswith("203 OK SETTINGS"), 3)[1])

    def test_exactly_one_final_event_in_order(self):
        m = self.start()
        r = m.speak("Uma frase simples para o teste.")
        ev = r["events"]
        self.assertEqual(r["final"], "702")
        self.assertEqual([e for e in ev if e[:3] in ("702", "703")], ["702 END"])
        self.assertLess(ev.index("701 BEGIN"), ev.index("702 END"))
        self.assertLess(r["begin_ms"], 100)

    def test_marks_fire_in_order_and_on_time(self):
        m = self.start()
        since = m.mark()
        m.send('SPEAK\n<speak><mark name="a"/>Primeira parte da frase. <mark name="b"/>Segunda parte da frase com mais palavras. <mark name="c"/>Terceira.</speak>\n.\n')
        ta = tb = tc = te = None
        for name in ("700-a", "700-b", "700-c", "702 END"):
            t, l = m.wait(lambda s, n=name: s == n, 20, since)
            self.assertIsNotNone(l, name)
            if name == "700-a": ta = t
            if name == "700-b": tb = t
            if name == "700-c": tc = t
            if name == "702 END": te = t
        self.assertLess(ta, tb); self.assertLess(tb, tc); self.assertLess(tc, te)
        self.assertGreater(tb - ta, 0.8, "a marca b deveria vir bem depois da a (acompanha o audio, nao a sintese)")

    def test_stop_event_is_immediate_and_new_speech_starts_fast(self):
        m = self.start()
        for t in ("aquecendo o motor com algumas frases diferentes", "outra frase para aquecer a voz", "mais uma frase qualquer para aquecer"):
            m.speak(t)                         # a primeira fala depois da partida e lenta em maquina fria; mede-se em regime
        stops, begins = [], []
        for i in range(5):
            since = m.mark()
            m.send("SPEAK\n<speak>%s</speak>\n.\n" % ("Texto longo e inédito número %d para ser cancelado no meio da leitura. " % i * 5))
            m.wait(lambda s: s.startswith("701"), 5, since); time.sleep(0.3)
            s2 = m.mark(); t0 = time.time(); m.send("STOP\n")
            t, l = m.wait(lambda s: s.startswith("703"), 2, s2)
            self.assertIsNotNone(l); stops.append((t - t0) * 1000)
            t1 = time.time(); m.send("SPEAK\n<speak>Nova fala depois do cancelamento número %d, mais comprida que o limite curto.</speak>\n.\n" % i)
            tb, lb = m.wait(lambda s: s.startswith("701"), 5, s2); self.assertIsNotNone(lb); begins.append((tb - t1) * 1000)
            self.assertIsNotNone(m.wait(lambda s: s[:3] in ("702", "703"), 20, s2)[1]); m.send("STOP\n"); time.sleep(0.3)
        stops.sort(); begins.sort()
        self.assertLess(stops[len(stops) // 2], 20, stops)
        self.assertLess(begins[len(begins) // 2], 100, begins)

    def test_duplicate_short_message_is_adopted_into_one_utterance(self):
        """O Orca manda 'enter' duas vezes com um cancelamento no meio; deve sair UM 'enter' inteiro."""
        m = self.start()
        enter = '<speak><mark name="0:5"/>enter</speak>'
        m.speak("aquecimento")
        base = m.audio_seconds()
        m.send("SPEAK\n%s\n.\n" % enter)
        time.sleep(0.09)
        s2 = m.mark(); m.send("STOP\n")
        self.assertIsNotNone(m.wait(lambda s: s.startswith("703"), 2, s2)[1])
        time.sleep(0.015)
        m.send("SPEAK\n%s\n.\n" % enter)
        t, l = m.wait(lambda s: s.startswith("702"), 10, s2)
        self.assertIsNotNone(l, "a mensagem adotada nao recebeu evento final")
        time.sleep(0.3)
        got = m.audio_seconds() - base
        self.assertLess(got, 0.8, "tocou mais de um 'enter' (%.2f s)" % got)
        self.assertGreater(got, 0.3)
        self.assertIn("ADOTADA", m.log())

    def test_short_key_echo_is_not_cut_by_following_long_text(self):
        """O Orca fala "tab", cancela uns 40 ms depois e fala o nome do campo. A tecla deve tocar ate o minimo (MinPlayMs)."""
        m = self.start(os.environ.get("VZ_MINPLAY", "MinPlayMs 350") + "\n")
        m.speak("aquecimento"); time.sleep(0.3)
        ref_n0 = len(m.pcm()); m.speak('<mark name="0:3"/>tab'); time.sleep(0.4)
        tab_ref = sum(1 for v in m.pcm()[ref_n0:] if abs(v) > 300)
        time.sleep(0.3)
        n0 = len(m.pcm()); s0 = m.mark(); t0 = time.time(); nl0 = m.log().count("LAT total")
        m.send('SPEAK\n<speak><mark name="0:3"/>tab</speak>\n.\n')
        m.wait(lambda s: s.startswith("701"), 3, s0)
        tt = time.time()
        while m.log().count("LAT total") <= nl0 and time.time() - tt < 3: time.sleep(0.005)   # a tecla ja esta tocando
        time.sleep(0.04); m.send("STOP\n"); time.sleep(0.01)
        m.send("SPEAK\n<speak>Botao de opcao marcado, preferencias de fala.</speak>\n.\n")
        tb, lb = m.wait(lambda s: s.startswith("701"), 5, m.mark() - 1 if False else s0 + 2)
        self.assertEqual(m.wait(lambda s: s[:3] in ("702",), 15, s0)[1][:3], "702")
        time.sleep(0.4)
        a = m.pcm()[n0:]
        first = 0
        # trecho sonoro inicial: do primeiro som ate a primeira pausa de 120 ms
        nz = [i for i, v in enumerate(a) if abs(v) > 300]
        end = nz[0]
        for i in nz:
            if i - end > 22050 * 0.12: break
            end = i
        first = sum(1 for v in a[nz[0]:end + 1] if abs(v) > 300)
        self.assertGreater(first, tab_ref * 0.9, "a tecla foi cortada: tocou %d de %d amostras sonoras" % (first, tab_ref))
        self.assertIn("ADIADA", m.log())

    def test_short_key_echo_is_not_cut_by_following_short_text(self):
        """O Orca fala "tab", cancela uns 40 ms depois e fala o nome do campo. A tecla deve tocar ate o minimo (MinPlayMs)."""
        m = self.start(os.environ.get("VZ_MINPLAY", "MinPlayMs 350") + "\n")
        m.speak("aquecimento"); time.sleep(0.3)
        ref_n0 = len(m.pcm()); m.speak('<mark name="0:3"/>tab'); time.sleep(0.4)
        tab_ref = sum(1 for v in m.pcm()[ref_n0:] if abs(v) > 300)
        time.sleep(0.3)
        n0 = len(m.pcm()); s0 = m.mark(); t0 = time.time()
        m.send('SPEAK\n<speak><mark name="0:3"/>tab</speak>\n.\n')
        m.wait(lambda s: s.startswith("701"), 3, s0)
        time.sleep(0.04); m.send("STOP\n"); time.sleep(0.01)
        m.send('SPEAK\n<speak><mark name="0:10"/>Categorias</speak>\n.\n')
        tb, lb = m.wait(lambda s: s.startswith("701"), 5, m.mark() - 1 if False else s0 + 2)
        self.assertEqual(m.wait(lambda s: s[:3] in ("702",), 15, s0)[1][:3], "702")
        time.sleep(0.4)
        a = m.pcm()[n0:]
        first = 0
        # trecho sonoro inicial: do primeiro som ate a primeira pausa de 120 ms
        nz = [i for i, v in enumerate(a) if abs(v) > 300]
        end = nz[0]
        for i in nz:
            if i - end > 22050 * 0.12: break
            end = i
        first = sum(1 for v in a[nz[0]:end + 1] if abs(v) > 300)
        self.assertGreater(first, tab_ref * 0.9, "a tecla foi cortada: tocou %d de %d amostras sonoras" % (first, tab_ref))
        self.assertIn("ADIADA", m.log())

    def test_volume_100_does_not_clip_and_rate_changes_duration(self):
        m = self.start()
        m.send("SET\nvolume=100\nrate=0\n.\n"); m.wait(lambda s: s.startswith("203 OK SETTINGS"), 3)
        m.speak("Isto é um teste de volume da voz, com várias palavras fortes e sílabas altas.")
        a = m.pcm()
        self.assertGreater(len(a), 1000)
        self.assertLess(max(abs(v) for v in a), 30000, "o volume 100 do servidor saturou o audio")
        n0 = sum(1 for v in a if v)
        m.send("SET\nrate=67\n.\n"); m.wait(lambda s: s.startswith("203 OK SETTINGS"), 3)
        m.speak("Isto é um teste de volume da voz, com várias palavras fortes e sílabas altas.")
        n1 = sum(1 for v in m.pcm() if v) - n0
        self.assertLess(n1, n0 * 0.6, "a velocidade +67 deveria encurtar bastante a fala")

    def test_hostile_input_does_not_kill_the_module(self):
        m = self.start()
        for cmd in ('SPEAK\n<speak>\x01\x1b\\mrk=9\\ &lt; &bogus; <unknown a="b">x</unknown> <mark name="</speak>\n.\n',
                    'SPEAK\n<speak>' + 'palavra ' * 20000 + '</speak>\n.\n',
                    'SPEAK\n<speak><mark name="' + 'x' * 5000 + '"/>oi</speak>\n.\n',
                    'CHAR\na\nb\n.\n', 'SOUND_ICON\nx\n.\n', 'KEY\nControl_A\n.\n'):
            s = m.mark(); m.send(cmd); m.wait(lambda l: l[:3] in ("702", "703", "305", "301", "200"), 5, s)
            m.send("STOP\n"); time.sleep(0.2)
        self.assertIsNone(m.p.poll(), "o modulo morreu com entrada hostil")
        m.p.stdin.write(b"SPEAK\n<speak>abc \xff\xfe\xc3\x28 \xe2\x82 def</speak>\n.\n"); m.p.stdin.flush(); time.sleep(0.5)
        self.assertEqual(m.speak("Ainda vivo.")["final"], "702")


if __name__ == "__main__":
    unittest.main(verbosity=2)
