"""Lista de teclas (KeyFile): protege a fala de uma tecla curta e registra candidatas no log."""
import os, time
from harness import ModuleTestCase


def par(m, primeira, segunda, espera=0.04):
    m.speak("aquecimento"); time.sleep(0.3)
    n0 = m.log().count("LAT total")
    m.send("SPEAK\n<speak>%s</speak>\n.\n" % primeira)
    m.wait(lambda s: s.startswith("701"), 3, m.mark() - 1 if False else 0)
    t0 = time.time()
    while m.log().count("LAT total") <= n0 and time.time() - t0 < 3: time.sleep(0.005)   # a primeira fala ja esta tocando (builds lentos, como o ASan, demoram mais)
    time.sleep(espera); m.send("STOP\n"); time.sleep(0.01)
    m.send("SPEAK\n<speak>%s</speak>\n.\n" % segunda)
    time.sleep(1.5)


class TestKeys(ModuleTestCase):
    def test_unknown_short_text_is_cut_and_logged_as_candidate(self):
        m = self.start("MinPlayMs 350\n")
        par(m, "Zorbax", "Categorias")
        log = m.log()
        self.assertNotIn("ADIADA", log)
        self.assertIn("TECLA? 'Zorbax'", log)

    def test_keyfile_name_is_protected_and_reloads(self):
        kf = os.path.join(self.tmp, "teclas.txt")
        open(kf, "w").write("# teste\nZorbax\n")
        m = self.start("MinPlayMs 350\nKeyFile %s\n" % kf)
        par(m, "Zorbax", "Categorias")
        log = m.log()
        self.assertIn("ADIADA", log)
        self.assertIn("lista de teclas recarregada: 1 nomes", log)
        self.assertNotIn("TECLA? 'Zorbax'", log)

    def test_keyfile_edit_is_picked_up_without_restart(self):
        kf = os.path.join(self.tmp, "teclas.txt")
        open(kf, "w").write("# vazio\n")
        m = self.start("MinPlayMs 350\nKeyFile %s\n" % kf)
        par(m, "Zorbax", "Categorias"); self.assertNotIn("ADIADA", m.log())
        time.sleep(1.1); open(kf, "w").write("Zorbax\n"); os.utime(kf, (time.time() + 5, time.time() + 5))
        time.sleep(1.2)
        par(m, "Zorbax", "Outra coisa")
        self.assertIn("ADIADA", m.log())

    def test_builtin_names_still_work(self):
        m = self.start("MinPlayMs 350\n")
        par(m, '<mark name="0:3"/>tab', '<mark name="0:10"/>Categorias')
        self.assertIn("ADIADA", m.log())

    def _modificador_sozinho(self, conf):
        m = self.start(conf)
        m.speak("aquecimento"); time.sleep(0.3)
        n0 = m.log().count("LAT total")
        m.send("SPEAK\n<speak><mark name=\"0:5\"/>shift <mark name=\"6:8\"/>da <mark name=\"9:17\"/>esquerda</speak>\n.\n")
        t0 = time.time()
        while m.log().count("LAT total") <= n0 and time.time() - t0 < 3: time.sleep(0.005)
        time.sleep(0.03); m.send("STOP\n")                          # o Orca cortou a tecla e nao falou mais nada (shift+tab no terminal)
        time.sleep(0.25)
        return m

    def test_modifier_alone_is_allowed_to_finish(self):
        m = self._modificador_sozinho("MinPlayMs 350\nModHoldMs 700\n")
        log = m.log()
        self.assertIn("MODIFICADOR", log)
        self.assertNotIn("CORTE:", log.split("MODIFICADOR")[-1])    # 250 ms depois do STOP o audio ainda nao foi cortado

    def test_modifier_hold_can_be_turned_off(self):
        m = self._modificador_sozinho("MinPlayMs 350\nModHoldMs 0\n")
        log = m.log()
        self.assertNotIn("MODIFICADOR", log)
        self.assertIn("CORTE:", log)

    def test_orca_key_names_from_its_own_translations(self):
        """v6: nomes de teclas tirados do keynames.py e dos .po do Orca ("tab da esquerda" e o ISO_Left_Tab do shift+tab)."""
        m = self.start("MinPlayMs 350\n")
        par(m, '<mark name="0:14"/>tab da esquerda', '<mark name="0:10"/>Categorias')
        log = m.log()
        self.assertIn("ADIADA", log)
        self.assertNotIn("TECLA?", log)

    def test_modifier_is_not_cut_by_the_combined_key(self):
        """shift+tab: o Orca fala "shift" e logo depois "tab"; o "shift" deve tocar o minimo antes."""
        m = self.start("MinPlayMs 350\n")
        par(m, '<mark name="0:5"/>shift', '<mark name="0:3"/>tab')
        self.assertIn("ADIADA", m.log())

    def test_two_plain_keys_still_cut_each_other(self):
        m = self.start("MinPlayMs 350\n")
        par(m, '<mark name="0:3"/>tab', '<mark name="0:5"/>enter')
        self.assertNotIn("ADIADA", m.log())
