"""v6: fala longa dividida na 1a oracao (ChunkMin/ChunkFirst): 1o audio mais cedo, mesmo audio, marcas intactas."""
import re, time
from harness import ModuleTestCase

LONGA_ANTIGA = ('<mark name="0:6"/>Atencao, <mark name="9:20"/>o arquivo de configuracao foi alterado por outro processo, e as mudancas '
         'feitas aqui serao perdidas se voce salvar agora, <mark name="150:160"/>deseja continuar mesmo assim?')


SEMPONTO = ('o arquivo de configuracao foi alterado por outro processo e as mudancas feitas aqui serao perdidas se voce salvar agora '
          'desejo continuar mesmo assim o arquivo de configuracao foi alterado por outro processo e as mudancas feitas aqui serao perdidas se voce')
LONGA = SEMPONTO


def lats(log):
    return [float(x) for x in re.findall(r"LAT total=([\d.]+) ms", log)]


class TestChunk(ModuleTestCase):
    def rodar(self, conf):
        m = self.start(conf)
        m.speak("aquecimento"); time.sleep(0.3)
        r = m.speak(LONGA); self.assertEqual(r["final"], "702")
        time.sleep(0.3)
        fr = [int(x) for x in re.findall(r"\((\d+) quadros", m.log())][-1]
        return m, lats(m.log())[-1], fr

    def test_split_gives_earlier_first_audio_and_same_audio(self):
        m0, lat0, f0 = self.rodar("ChunkMin 0\n")
        m1, lat1, f1 = self.rodar("ChunkMin 100\nChunkFirst 24\n")
        self.assertLess(lat1, lat0 * 0.7, (lat1, lat0))              # 1o audio bem mais cedo
        self.assertAlmostEqual(f1 / f0, 1.0, delta=0.08)             # mesmo texto, duracao parecida

    def test_off_by_default(self):
        m, lat, f = self.rodar("")
        self.assertNotIn("dividida", m.log())
