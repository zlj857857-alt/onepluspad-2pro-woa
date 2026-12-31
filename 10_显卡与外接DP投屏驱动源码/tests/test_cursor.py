from pathlib import Path
import subprocess, tempfile
s=(Path(__file__).resolve().parents[1] / 'kernel_km_erhai_gpu/dpu.c').read_text()
assert 'LONG px=d->CursorX;' in s and 'LONG py=d->CursorY;' in s
start=s.index('static LONG CursorOrigin(')
end=s.index('NTSTATUS A830DpuSetPointerPosition',start)
body=s[start:end]
source=('''#include <stdint.h>
#include <assert.h>
#include <stdio.h>
typedef int32_t LONG;
typedef int64_t LONGLONG;
typedef uint32_t ULONG;
'''+body+'''
int main(void){
    const int sizes[]={3392,2400};
    for(int k=0;k<2;k++){
        int dim=sizes[k];
        for(int hot=0;hot<256;hot++)
            for(int pt=0;pt<dim;pt+=3){
                assert(CursorOrigin(pt-hot,hot,dim,dim)+hot==pt);
                assert(CursorOrigin(pt/2-hot,hot,dim/2,dim)+hot==(pt/2)*2);
            }
    }
    puts("PASS: native, off-screen edges, 2x scaling, hotspot 0..255");
}
''')
with tempfile.TemporaryDirectory() as tmp:
    c = Path(tmp) / 'cursor.c'
    binary = Path(tmp) / 'cursor'
    c.write_text(source)
    subprocess.run(['clang', '-std=c11', '-fsanitize=undefined', '-Werror', '-Wall', c, '-o', binary], check=True)
    subprocess.run([binary], check=True)
