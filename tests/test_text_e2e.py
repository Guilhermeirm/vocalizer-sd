"""Fase 2 ponta a ponta com o motor real: prosodia muda o audio, dicionario e perfil tecnico, teclas por idioma."""
import os, time, unittest
from harness import ModuleTestCase


def sonoro(m, n0):
    return sum(1 for v in m.pcm()[n0:] if abs(v) > 300)


class TestTextE2E(ModuleTestCase):
    def falar(self, m, ssml):
        n0 = len(m.pcm()); r = m.speak(ssml); time.sleep(0.4)
        self.assertEqual(r["final"], "702", ssml)
        return sonoro(m, n0)

    def test_prosody_rate_changes_duration_and_restores(self):
        m = self.start()
        m.speak("aquecimento")
        base = self.falar(m, "Esta é uma frase de teste para medir a velocidade da fala.")
        rapido = self.falar(m, '<prosody rate="x-fast">Esta é uma frase de teste para medir a velocidade da fala.</prosody>')
        lento = self.falar(m, '<prosody rate="x-slow">Esta é uma frase de teste para medir a velocidade da fala.</prosody>')
        self.assertLess(rapido, base * 0.7, "x-fast deveria encurtar a fala")
        self.assertGreater(lento, base * 1.4, "x-slow deveria alongar a fala")
        # depois do fechamento, a velocidade volta ao normal dentro da mesma fala
        meio = self.falar(m, '<prosody rate="x-fast">Esta é uma frase</prosody> de teste para medir a velocidade da fala.')
        self.assertGreater(meio, rapido * 1.15)
        self.assertLess(meio, base)

    def test_prosody_volume_changes_level(self):
        m = self.start()
        m.speak("aquecimento")
        n0 = len(m.pcm()); m.speak('<prosody volume="20">Teste de volume.</prosody>'); time.sleep(0.4)
        baixo = max(abs(v) for v in m.pcm()[n0:])
        n1 = len(m.pcm()); m.speak('<prosody volume="80">Teste de volume.</prosody>'); time.sleep(0.4)
        alto = max(abs(v) for v in m.pcm()[n1:])
        self.assertLess(baixo, alto * 0.5, (baixo, alto))

    def test_technical_profile_speaks_ip_and_user_dictionary_works(self):
        dic = os.path.join(self.tmp, "dic.txt")
        with open(dic, "w") as f:
            f.write("kubectl = cube cétel\n")
        m = self.start("DictFile %s\nProfile technical\n" % dic)
        m.speak("aquecimento")
        ip = self.falar(m, "192.168.0.1")
        self.assertGreater(ip, 22050 * 1.5, "o IP deveria ser lido por extenso (varios segundos)")
        mac = self.falar(m, "ff:ff:ff:ff:ff:ff")
        self.assertGreater(mac, 22050 * 2)
        self.assertGreater(self.falar(m, "kubectl"), 22050 * 0.5)
        self.assertIn("dicionario: 1 entradas", m.log())

    def test_default_profile_leaves_text_alone(self):
        m = self.start("Profile default\n")
        m.speak("aquecimento")
        tecnico = self.falar(m, "192.168.0.1")
        self.assertGreater(tecnico, 0)       # ainda fala, so que do jeito do motor

    def test_keys_by_language_and_symbols(self):
        m = self.start()
        m.speak("aquecimento")
        for kind, text in (("KEY", "Control_A"), ("KEY", "alt_f4"), ("KEY", "Up"), ("CHAR", "@"), ("CHAR", "a"), ("KEY", "shift_Page_Up")):
            n0 = len(m.pcm()); r = m.speak(text, kind=kind, ssml=False); time.sleep(0.3)
            self.assertEqual(r["final"], "702", (kind, text))
            self.assertGreater(sonoro(m, n0), 1000, (kind, text))
        m.send("SET\nlanguage=en\n.\n"); m.wait(lambda s: s.startswith("203 OK SETTINGS"), 3)
        n0 = len(m.pcm()); r = m.speak("Up", kind="KEY", ssml=False); time.sleep(0.3)
        self.assertEqual(r["final"], "702"); self.assertGreater(sonoro(m, n0), 1000)

    def test_hostile_ssml_with_new_tags(self):
        m = self.start()
        for ssml in ('<prosody rate="%s">x</prosody>' % ("9" * 400), '<prosody pitch="-1000st" volume="-9999dB">x</prosody>',
                     '<emphasis level="strong">' * 30 + "x", '<sub alias="' + "y" * 5000 + '">z</sub>', "192.168.0." * 25):
            longo = ssml.startswith("192.")      # leitura enorme: so interessa que aceite, nao trave e responda ao STOP
            r = m.speak(ssml, timeout=6 if longo else 40)
            if not longo:
                self.assertIn(r["final"], ("702", "703"), ssml[:40])
            m.send("STOP\n"); time.sleep(0.2)
        self.assertIsNone(m.p.poll()); self.assertEqual(m.speak("Ainda vivo.")["final"], "702")


class TestDictReload(ModuleTestCase):
    def test_dictionary_edit_applies_without_restart(self):
        dic = os.path.join(self.tmp, "dic.txt"); open(dic, "w").write("# vazio\n")
        m = self.start("DictFile %s\nLogText yes\n" % dic)
        m.speak("aquecimento"); time.sleep(1.2)
        time.sleep(1.1)
        open(dic, "w").write("kubectl = cube cétel\n"); time.sleep(1.2)
        m.speak("kubectl", ssml=False); time.sleep(0.4)
        self.assertIn("dicionario recarregado (1 entradas)", m.log())
        open(dic, "w").write("kubectl = cube cétel\nfoo = fu\n"); time.sleep(1.2)
        m.speak("foo", ssml=False)
        self.assertIn("dicionario recarregado (2 entradas)", m.log())


if __name__ == "__main__":
    unittest.main(verbosity=2)
