from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))


def mock_startupinfo(test):
    """Allow tests with a mocked Popen to check Windows launch options on other hosts."""
    if not hasattr(subprocess, 'STARTUPINFO'):
        test.enterContext(patch.object(subprocess, 'STARTUPINFO', lambda: SimpleNamespace(dwFlags=0), create=True))
        test.enterContext(patch.object(subprocess, 'STARTF_USESHOWWINDOW', 1, create=True))
