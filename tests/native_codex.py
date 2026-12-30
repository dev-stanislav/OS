"""Opt-in native Codex smoke check. Build native-initrd first. No account or network."""
import argparse
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tests.harness.qemu import VM  # noqa: E402
from tests.test_boot import shell  # noqa: E402


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", choices=("debug", "release"), default="release")
    args = parser.parse_args()
    build = ROOT / "build" / ("x86_64-" + args.mode)
    with VM(arch="x86_64", name="native-codex", out_dir=str(ROOT / "tests/out"),
            kernel=str(build / "kernel"), initrd=str(build / "native.tar"),
            cmdline="console=ttyS0", memory=1024,
            extra=("-accel", "tcg,tb-size=48"), net=None) as vm:
        shell(vm)
        for command, marker in (("codex --status", "MiniOS x86-64 (native ELF)"),
                                ("codex --version", "codex-cli 0.162.1"),
                                ("rg --version", "ripgrep")):
            answer = vm.run("su user -c '" + command + "'", timeout=60, check=True)
            assert marker in answer, answer
            print(answer.splitlines()[0], flush=True)
        pos = len(vm.serial)
        vm.send_serial("su user -c 'cd /Users/user; export TERM=xterm-256color; codex'\n")
        vm.wait_serial("Welcome", timeout=90, start=pos)
        vm.wait_serial("ChatGPT", timeout=20, start=pos)
        assert "disk I/O error" not in vm.serial[pos:]
        print("Codex reached the account chooser on MiniOS. No credentials supplied.")


if __name__ == "__main__":
    main()
