"""O processo do motor roda isolado: sem ler o resto do disco, sem rede, sem exec, sem fork."""
import os, re, unittest
from harness import ModuleTestCase


class TestSandbox(ModuleTestCase):
    def test_sandbox_blocks_what_a_compromised_dll_would_try(self):
        if os.environ.get("VZ_SANDBOX") == "off": self.skipTest("sandbox desligado de proposito (suite com sanitizers)")
        m = self.start(env={"VZ_SANDBOX_SELFTEST": "1"})
        self.assertTrue(m.wait_log("isolamento:", 5))
        log = m.log()
        if "Landlock indisponivel" in log:
            self.skipTest("Landlock indisponivel neste kernel")
        self.assertIn("Landlock ativo", log); self.assertIn("seccomp ativo", log)
        def res(what):
            mm = re.search(r"selftest: %s -> (.*)" % re.escape(what), log); self.assertIsNotNone(mm, what); return mm.group(1).strip()
        self.assertNotEqual(res("abrir /etc/passwd"), "PERMITIDO")
        self.assertEqual(res("listar a pasta da voz"), "permitido")
        self.assertNotEqual(res("criar socket de rede"), "PERMITIDO")
        self.assertNotEqual(res("execve"), "PERMITIDO")
        self.assertNotEqual(res("fork"), "PERMITIDO")
        self.assertNotEqual(res("criar pasta em /tmp"), "PERMITIDO")
        self.assertEqual(m.speak("A voz continua funcionando dentro do isolamento.")["final"], "702")
        self.assertGreater(m.audio_seconds(), 1.0)

    def test_sandbox_can_be_disabled(self):
        m = self.start("Sandbox off\n")
        self.assertTrue(m.wait_log("sandbox desligado", 5))
        self.assertEqual(m.speak("Sem isolamento.")["final"], "702")


if __name__ == "__main__":
    unittest.main(verbosity=2)
