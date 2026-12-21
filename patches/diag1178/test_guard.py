from pathlib import Path
import subprocess, tempfile
src = Path(__file__).with_name('ResetGuard.hpp').read_text()
src = src.replace('__asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (hz));', 'hz = freq;').replace('__asm__ volatile ("dsb sy" ::: "memory");', 'barriers++;')
assert '__asm__' not in src
mock = r'''
#include <cassert>
#include <cstdint>
#include <cstring>
using vm_offset_t = uintptr_t;
using vm_size_t = uintptr_t;
unsigned mode=3, delay=600, touch=4, barriers=0, writes=0;
uint64_t now=12345, freq=1000;
bool mapped=true, missing=false;
uint64_t counter(){return now;}
bool PE_parse_boot_argn(const char *key,unsigned *v,unsigned){
  *v=!strcmp(key,"auto-mode")?mode:!strcmp(key,"touch")?touch:delay;
  return !missing;
}
extern "C" uintptr_t ml_io_map(uintptr_t p, uintptr_t s){assert(p==0x1c007000 && s==4096); return mapped?1:0;}
unsigned read32(uintptr_t p,unsigned off){assert(p==1 && off==0x24);return 0xabcd;}
void write32(uintptr_t p,unsigned off,unsigned val){
  assert(p==1 && barriers==writes);
  if(writes%2) assert(off==0x14 && val==0x1209);
  else assert(off==0x24 && val==0xabc3);
  writes++;
}
'''
tests = r'''
int main(){
  for(auto p:{&mode,&delay,&touch}){unsigned saved=*p; *p=0; armResetGuard(); assert(!resetDeadline); *p=saved;}
  missing=true; armResetGuard(); assert(!resetDeadline); missing=false;
  mapped=false; armResetGuard(); assert(!resetDeadline); mapped=true;
  freq=0; armResetGuard(); assert(!resetDeadline); freq=1000;
  checkResetGuard(); assert(!writes);
  armResetGuard(); assert(tb365fc_reset_remaining()==750);
  now+=749999; checkResetGuard(); assert(!writes && tb365fc_reset_remaining()==1);
  now++; for(int i=0;i<4;i++) checkResetGuard(); assert(writes==2 && barriers==2);
  now+=999; checkResetGuard(); assert(writes==2);
  now++; checkResetGuard(); assert(writes==4 && barriers==4);
}
'''
with tempfile.TemporaryDirectory() as d:
    exe = Path(d)/'test'
    subprocess.run(['g++','-std=c++17','-include','initializer_list','-x','c++','-','-o',exe],input=mock+src+tests,text=True,check=True)
    subprocess.run([exe],check=True)
print('reset guard mock OK')
