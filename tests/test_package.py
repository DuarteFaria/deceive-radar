import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "scripts"))

from package import build, install  # noqa: E402


class PackageTest(unittest.TestCase):
    def test_shipped_lua_compiles(self):
        from lupa import lua54
        compile_error = lua54.LuaRuntime().eval("function(source, name) return select(2, load(source, '=' .. name)) end")
        for script in (Path(__file__).resolve().parent.parent / "mod").rglob("*.lua"):
            with self.subTest(script=script.name):
                self.assertIsNone(compile_error(script.read_text(encoding="utf-8"), script.name))

    def test_build_and_install_enable_the_mod_like_briefcase(self):
        folder = Path(tempfile.mkdtemp())
        archive = build("1.2.3", "someone/deceive-radar", folder / "dist")
        catalog = json.loads((folder / "dist" / "catalog.json").read_text())
        self.assertEqual([mod["id"] for mod in catalog["mods"]], ["diradar"])
        with zipfile.ZipFile(archive) as package:
            names = package.namelist()
        self.assertTrue(all(name.startswith("ue4ss/Mods/diradar/") for name in names))
        self.assertIn("ue4ss/Mods/diradar/Scripts/main.lua", names)
        self.assertIn("ue4ss/Mods/diradar/LICENSE", names)
        self.assertIn("ue4ss/Mods/diradar/Data/config.json", names)  # Briefcase offers Settings only when it exists
        mods = folder / "server" / "ue4ss" / "Mods" / "mods.txt"
        mods.parent.mkdir(parents=True)
        mods.write_text("briefcase-observer : 1\ndiradar : 0\n")
        install(archive, folder / "server")
        self.assertEqual(mods.read_text().splitlines(), ["briefcase-observer : 1", "diradar : 1"])
        self.assertTrue((mods.parent / "diradar" / "Data" / "radar.jsonl").is_file())


if __name__ == "__main__":
    unittest.main()
