"""Run with make check in the development VM."""
import subprocess


def check():
    valid = {"0091FF": "rgb(0, 145, 255)", "#fff": "rgb(255, 255, 255)",
             "aBc": "rgb(170, 187, 204)", "#000000": "rgb(0, 0, 0)"}
    for color, expected in valid.items():
        result = subprocess.run(["./color", color], text=True, capture_output=True, check=True)
        assert result.stdout == expected + "\n" and not result.stderr, color
    invalid = ("", "f0", "#feef", "fff1234", "0xy", "#0 1")
    for color in invalid:
        result = subprocess.run(["./color", color], text=True, capture_output=True)
        assert result.returncode == 2 and result.stderr and not result.stdout, color
    print(f"ColorTool passed {len(valid) + len(invalid)} checks.")


if __name__ == "__main__":
    check()
