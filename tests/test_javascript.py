"""The JS runtime must also work when built against the guest's own C library."""
from tests.test_boot import shell, power_off

KIND = "boot"


def test_quickjs(context):
    with context.vm("quickjs", initrd=context.initrd, memory=512, cmdline="console=ttyS0", net=None) as vm:
        shell(vm)
        output = vm.run("/Developer/Tests/quickjs", check=True, timeout=25)
        assert "quickjs: ok" in output, output
        power_off(vm)
