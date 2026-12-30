"""Install the optional Wine compatibility kit."""
from pathlib import Path
import sys

if __package__:
    from . import ubuntukit
else:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    import ubuntukit

if __name__ == '__main__':
    ubuntukit.main('wine')
