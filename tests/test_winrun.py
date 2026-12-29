"""Run Windows console applications inside an isolated MiniOS VM."""
from tests.test_boot import shell, power_off

KIND = "boot"


def test_winrun(context):
    with context.vm("winrun", initrd=context.initrd, memory=512, cmdline="console=ttyS0", net=None) as vm:
        shell(vm)
        files = vm.run("winrun --list")
        for name in ("Counter", "Convert", "Stopwatch32", "Echo64", "Hello32", "Welcome32"):
            assert "/Library/Windows/%s.exe" % name in files, files
        info = vm.run("winrun --info counter.EXE")
        assert "PE32+ x64 Windows desktop" in info and "user32.dll" in info, info
        hello = vm.run('winrun Hello32.exe "quoted text" 15', check=True)
        assert "Hello from Windows x86!" in hello and "Sum 1..10 = 55" in hello, hello
        assert '"quoted text" 15' in hello, hello
        echo = vm.run("echo MiniOS | winrun /Library/Windows/Echo64.exe", check=True)
        assert "Hello, MiniOS!" in echo, echo
        error = vm.run("echo test > /tmp/invalid.exe && winrun /tmp/invalid.exe")
        assert "MZ header missing" in error, error
        power_off(vm)
