from pathlib import Path
import json, subprocess
D=Path(__file__).resolve().parent
T=Path('Repository/UniXNU/out/tb365fc/ipados-17.7.11-21H461/tb365fc/tree').resolve()
a=json.loads((T/'build/armcpu/compile-command.json').read_text())
i=a.index(str(T/'drivers/ArmCpu/ArmCpu.cpp'))
a[i]=str(D/'ArmCpu.cpp')
a[a.index('-o')+1]=str(D/'ArmCpu.o')
a.append('-Wno-unused-but-set-global')
subprocess.run(a,cwd='/var/tmp/unixnu-tb365fc-build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837/iokit/DEVELOPMENT',check=True)
subprocess.run(['llvm-ar-19','rcsD',D/'libArmCpu.a',D/'ArmCpu.o'],check=True)
