import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
STARTERS = ROOT / "cli-starters"
ERROR = (
    b'{"protocol":1,"error":{"code":"invalid_arguments","message":'
    b'"expected sort --format json|int32 --input F --output F [--nodes N --levels F] [--threads N]"}}\n'
)


def json_line(value):
    return (json.dumps(value, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")


class ContractTests:
    @classmethod
    def setUpClass(cls):
        selected = os.environ.get("TEST_CLI_LANGUAGE")
        if selected not in (None, "none", "go", "rust", "cpp"):
            raise RuntimeError("TEST_CLI_LANGUAGE must be none, go, rust, or cpp")
        if selected == "none":
            raise unittest.SkipTest("CLI toolchains disabled by TEST_CLI_LANGUAGE=none")
        if selected is not None and selected != cls.language:
            raise unittest.SkipTest("TEST_CLI_LANGUAGE selects " + selected)

        config_path = ROOT / "template.json"
        config = json.loads(config_path.read_text(encoding="utf-8")) if config_path.exists() else {}
        initialized = config.get("initialized", False) or (ROOT / "cli").is_dir()
        if initialized:
            configured = config.get("language")
            if configured not in ("go", "rust", "cpp"):
                raise RuntimeError("initialized template.json must configure a CLI language")
            if configured != cls.language:
                if selected is not None:
                    raise RuntimeError(
                        "TEST_CLI_LANGUAGE selects " + selected
                        + " but template.json configures " + configured
                    )
                raise unittest.SkipTest("initialized template selects " + configured)
            original = ROOT / "cli"
            executable_name = config["cli"]
        else:
            original = STARTERS / cls.language
            executable_name = "component-cli"
        if not original.is_dir():
            raise RuntimeError("missing CLI source directory: " + str(original))

        def unavailable(message):
            if selected is not None:
                raise RuntimeError("selected " + cls.language + " toolchain unavailable: " + message)
            raise unittest.SkipTest("unavailable toolchain: " + message)

        missing = [tool for tool in cls.tools if shutil.which(tool) is None]
        if missing:
            unavailable(", ".join(missing))
        compiler = None
        if cls.language == "cpp" and os.name != "nt":
            compiler = next(
                (shutil.which(tool) for tool in ("c++", "g++", "clang++") if shutil.which(tool)),
                None,
            )
            if compiler is None:
                unavailable("C++17 compiler")
        scratch = tempfile.TemporaryDirectory(prefix=".cli-test path ", dir=Path(__file__).parent)
        cls.addClassCleanup(scratch.cleanup)
        root = Path(scratch.name)
        source = root / "source"
        shutil.copytree(original, source)
        environment = os.environ.copy()
        executable_name += ".exe" if os.name == "nt" else ""
        execution_directory = root / "executables with spaces"
        execution_directory.mkdir()
        cls.executable = execution_directory / executable_name
        if cls.language == "go":
            environment.pop("GOOS", None)
            environment.pop("GOARCH", None)
            environment["CGO_ENABLED"] = "0"
            environment.update(
                GOCACHE=str(root / "go-cache"),
                GOPATH=str(root / "go-path"),
                GOTOOLCHAIN="local",
                GOPROXY="off",
                GOSUMDB="off",
            )
            commands = [["go", "build", "-o", str(cls.executable), "."]]
        elif cls.language == "rust":
            environment.pop("CARGO_BUILD_TARGET", None)
            environment["CARGO_TARGET_DIR"] = str(root / "target")
            built_executable = root / "target" / "release" / executable_name
            commands = [["cargo", "build", "--release", "--locked"]]
        else:
            build = root / "build"
            built_executable = build / executable_name
            commands = [
                ["cmake", "-S", str(source), "-B", str(build),
                 "-DCMAKE_BUILD_TYPE=Release",
                 *([] if os.name == "nt" else ["-DCMAKE_CXX_COMPILER=" + compiler]),
                 *(["-A", "x64"] if os.name == "nt" else [])],
                ["cmake", "--build", str(build), "--config", "Release"],
            ]
        for command in commands:
            # A cold release build can take several minutes on hosted runners.
            result = subprocess.run(
                command, cwd=source, env=environment, capture_output=True, timeout=900
            )
            if result.returncode:
                raise RuntimeError(
                    "build failed: " + repr(command) + "\n"
                    + result.stdout.decode("utf-8", errors="replace")
                    + result.stderr.decode("utf-8", errors="replace")
                )
        if cls.language == "cpp" and not built_executable.exists():
            built_executable = build / "Release" / executable_name
        if cls.language != "go":
            shutil.copy2(built_executable, cls.executable)

    def assert_result(self, arguments, status, stdout, stderr):
        result = subprocess.run(
            [os.fspath(self.executable), *arguments], capture_output=True, timeout=10
        )
        self.assertEqual(result.returncode, status)
        self.assertEqual(result.stdout, stdout)
        self.assertEqual(result.stderr, stderr)

    def run_sort(self, graph, arguments=()):
        with tempfile.TemporaryDirectory(prefix="sort-") as directory:
            folder = Path(directory)
            source = folder / "graph.json"
            output = folder / "result.json"
            source.write_text(json.dumps(graph, ensure_ascii=False), encoding="utf-8")
            result = subprocess.run(
                [os.fspath(self.executable), "sort", "--format", "json",
                 "--input", str(source), "--output", str(output), *arguments],
                capture_output=True, timeout=10,
            )
            payload = json.loads(output.read_text(encoding="utf-8")) if output.exists() else None
            return result, payload

    def test_version(self):
        self.assert_result(["--version"], 0, b'{"protocol":1,"version":"21.0.1"}\n', b"")

    def test_sort_json(self):
        result, payload = self.run_sort(
            {"nodes": ["z", "a"], "edges": [["a", "b"], ["b", "z"]]}
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stderr, b"")
        self.assertEqual(json.loads(result.stdout), {
            "protocol": 1, "acyclic": True, "nodes": 3, "edges": 2})
        self.assertEqual(payload, {"order": ["a", "b", "z"], "levels": [0, 1, 2, 3]})

    def test_sort_integer_ids_and_isolated_nodes(self):
        result, payload = self.run_sort({"nodes": [5, 3], "edges": []})
        self.assertEqual(result.returncode, 0)
        self.assertEqual(json.loads(result.stdout), {
            "protocol": 1, "acyclic": True, "nodes": 2, "edges": 0})
        self.assertEqual(payload, {"order": [5, 3], "levels": [0, 2]})

    def test_sort_reports_a_cycle(self):
        result, payload = self.run_sort(
            {"edges": [["a", "b"], ["b", "c"], ["c", "a"], ["c", "d"]]}
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(json.loads(result.stdout), {
            "protocol": 1, "acyclic": False, "nodes": 4, "edges": 4})
        self.assertEqual(payload, {"order": ["b", "c", "a"], "levels": []})

    def test_sort_reads_stdin(self):
        result = subprocess.run(
            [os.fspath(self.executable), "sort", "--format", "json",
             "--input", "-", "--output", "-"],
            input=b'{"edges":[["a","b"]]}',
            capture_output=True, timeout=10,
        )
        self.assertEqual(result.returncode, 0)
        self.assertEqual(result.stderr, b"")
        self.assertEqual(json.loads(result.stdout), {
            "protocol": 1, "acyclic": True, "nodes": 2, "edges": 1})

    def test_sort_int32(self):
        import struct
        with tempfile.TemporaryDirectory(prefix="sort-") as directory:
            folder = Path(directory)
            source = folder / "edges.bin"
            output = folder / "order.bin"
            levels = folder / "levels.bin"
            source.write_bytes(b"".join(
                struct.pack("<II", a, b) for a, b in [(0, 1), (1, 2), (0, 2)]))
            result = subprocess.run(
                [os.fspath(self.executable), "sort", "--format", "int32",
                 "--input", str(source), "--output", str(output),
                 "--levels", str(levels), "--nodes", "3", "--threads", "2"],
                capture_output=True, timeout=10,
            )
            self.assertEqual(result.returncode, 0)
            self.assertEqual(result.stderr, b"")
            self.assertEqual(json.loads(result.stdout), {
                "protocol": 1, "acyclic": True, "nodes": 3, "edges": 3})
            self.assertEqual(output.read_bytes(), struct.pack("<III", 0, 1, 2))
            self.assertEqual(levels.read_bytes(), struct.pack("<IIII", 0, 1, 2, 3))

    def test_invalid_arguments(self):
        cases = [
            [], [""], ["unknown"], ["sort"], ["sort", "--format"],
            ["sort", "--format", "json", "--input", "x", "--output", "y", "--nodes", "1"],
            ["sort", "--format", "json", "--input", "", "--output", "y"],
            ["sort", "--format", "xml", "--input", "x", "--output", "y"],
            ["sort", "--format=json", "--input", "x", "--output", "y"],
            ["SORT", "--format", "json", "--input", "x", "--output", "y"],
            ["sort", "--Format", "json", "--input", "x", "--output", "y"],
            ["sort", "--format", "json", "--input", "x", "--output", "y", "extra"],
            ["--name", "World", "sort"], ["sort", "--version"],
            ["--version", "extra"], ["--version", "--version"],
            ["sort", "--format", "json", "--input", "x", "--output", "y", "--version"],
        ]
        for arguments in cases:
            with self.subTest(arguments=arguments):
                self.assert_result(arguments, 2, b"", ERROR)

    @unittest.skipUnless(os.name == "posix", "raw byte arguments require POSIX")
    def test_malformed_utf8(self):
        malformed = [
            b"\x80", b"\xff", b"\xc0\xaf", b"\xc1\xbf", b"\xc2",
            b"\xe2\x82", b"\xe2(\xa1", b"\xe0\x80\x80", b"\xed\xa0\x80",
            b"\xf0\x80\x80\x80", b"\xf4\x90\x80\x80", b"\xf5\x80\x80\x80",
            b"\xf8\x88\x80\x80\x80", b"valid\xfe",
        ]
        for value in malformed:
            for arguments in (
                [value],
                [b"--version", value],
                [value, b"sort"],
                [b"sort", value],
            ):
                with self.subTest(arguments=arguments):
                    self.assert_result(arguments, 2, b"", ERROR)


class GoCLI(ContractTests, unittest.TestCase):
    language = "go"
    tools = ("go",)


class RustCLI(ContractTests, unittest.TestCase):
    language = "rust"
    tools = ("cargo", "rustc")


class CppCLI(ContractTests, unittest.TestCase):
    language = "cpp"
    tools = ("cmake",)


if __name__ == "__main__":
    unittest.main()
