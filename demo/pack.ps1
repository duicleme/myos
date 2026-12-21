$ErrorActionPreference="Stop"
$o=[IO.File]::ReadAllBytes("$PWD\build\dusk.obj")
function U16($i){[BitConverter]::ToUInt16($o,$i)}
function U32($i){[BitConverter]::ToUInt32($o,$i)}
$found=0
for($i=0;$i -lt (U16 2);$i++){
 $s=20+40*$i
 if([Text.Encoding]::ASCII.GetString($o,$s,5) -eq '.text' -and (U32 ($s+16))){
  if((U16 ($s+32)) -or $found){throw 'Expected one relocation-free .text'}
  $start=U32 ($s+20)
  $size=U32 ($s+16)
  $found=1
 }
}
if(!$found){throw 'Missing code'}
# entry: lea rcx,[rip+2] / jmp +3 / int 80h / ret / Dusk
[byte[]]$stub=0x48,0x8d,0x0d,2,0,0,0,0xeb,3,0xcd,0x80,0xc3
$base=[Convert]::ToUInt64('ffff808000000000',16)
$ms=New-Object IO.MemoryStream
$w=New-Object IO.BinaryWriter($ms)
function Q([uint64]$n){$w.Write($n)}
function D([uint32]$n){$w.Write($n)}
function W([uint16]$n){$w.Write($n)}
$w.Write([byte[]](127,69,76,70,2,1,1,0,0,0,0,0,0,0,0,0))
W 2; W 62; D 1; Q $base; Q 64; Q 0; D 0; W 64; W 56; W 2; W 0; W 0; W 0
D 1; D 5; Q 4096; Q $base; Q 0; Q ($size+12); Q ($size+12); Q 4096
D 1; D 6; Q 0; Q ($base+65536); Q 0; Q 0; Q 518400; Q 4096
$ms.Position=4096
$w.Write($stub);$w.Write($o,$start,$size)
$data=$ms.ToArray()
[IO.File]::WriteAllBytes("$PWD\DUSK.ELF",$data)
Set-Content build/dusk.inc ('static const unsigned char dusk[]={' + ($data -join ',') + '};') -Encoding ascii

