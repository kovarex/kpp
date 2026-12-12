# The reference clang++ of the differential tests: KPP_DIFF_CXX, else an installed Visual Studio's
# (any edition: Community, Build Tools), asked of vswhere.
import os, subprocess, sys

def findCxx():
    if os.environ.get('KPP_DIFF_CXX'):
        return os.environ['KPP_DIFF_CXX']
    vswhere = os.path.join(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)'),
                           'Microsoft Visual Studio', 'Installer', 'vswhere.exe')
    out = subprocess.run([vswhere, '-all', '-products', '*', '-find', r'VC\Tools\Llvm\x64\bin\clang++.exe'],
                         capture_output=True, text=True).stdout.split('\n')
    # every installation's (-latest is VS 18's Build Tools here, which has none); VS 2022's first
    found = sorted((line.strip() for line in out if line.strip()), key=lambda p: '\\2022\\' not in p)
    if not found:
        sys.exit('differential: no clang++ (VS 2022\'s "C++ Clang tools" component, or KPP_DIFF_CXX)')
    return found[0]
