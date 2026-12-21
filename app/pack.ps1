$ErrorActionPreference="Stop"
$o=[IO.File]::ReadAllBytes("$PWD\build\app\editor.exe")
function U16($n){[BitConverter]::ToUInt16($o,$n)}
function U32($n){[BitConverter]::ToUInt32($o,$n)}
$pe=U32 60
$opt=$pe+24
if((U16 ($pe+4)) -ne 34404 -or (U16 $opt) -ne 523 -or (U32 ($opt+120)) -or (U32 ($opt+152))){throw "Expected import-free, RIP-relative AMD64 code"}
$base=[Convert]::ToUInt64("ffff808000000000",16)
# Match the C mailbox allocation without embedding a stale hard-coded size.
$limits=Get-Content "$PWD\include\editor_limits.h" -Raw
if($limits -notmatch '(?m)^#define ED_MAX (\d+)\s*$'){throw "ED_MAX missing"}
$editorMax=[uint64]$Matches[1]
$mailBytes=4*$editorMax+65536
if($limits -notmatch '(?m)^#define ED_MAIL_RVA 0x([0-9a-fA-F]+)\s*$'){throw "ED_MAIL_RVA missing"}
$mailRva=[Convert]::ToUInt64($Matches[1],16)
$stream=New-Object IO.MemoryStream
$w=New-Object IO.BinaryWriter($stream)
function Q([uint64]$n){$w.Write($n)}
function D([uint32]$n){$w.Write($n)}
function W([uint16]$n){$w.Write($n)}
$w.Write([byte[]](127,69,76,70,2,1,1,0,0,0,0,0,0,0,0,0))
W 2; W 62; D 1; Q ($base+(U32 ($opt+16))); Q 64; Q 0; D 0; W 64; W 56; W 4; W 0; W 0; W 0
$offset=4096
$parts=0
for($i=0;$i -lt (U16 ($pe+6));$i++){
 $s=$opt+(U16 ($pe+20))+40*$i
 $name=[Text.Encoding]::ASCII.GetString($o,$s,8).TrimEnd([char]0)
 if($name -eq '.pdata'){continue}
 $flags=@{'.text'=5;'.rdata'=4;'.data'=6}[$name]
 $mem=U32 ($s+8);$va=U32 ($s+12)
 $size=[Math]::Min([int]$mem,[int](U32 ($s+16)))
 if(!$flags -or !$mem -or ($va%4096) -or ($va+$mem -gt $mailRva)){throw "Invalid section $name"}
 $fileOffset=if($size){$offset}else{0}
 D 1;D $flags;Q $fileOffset;Q ($base+$va);Q 0;Q $size;Q $mem;Q 4096
 $parts++
 if($size){
  $hdr=$stream.Position
  $stream.Position=$offset
  $w.Write($o,(U32 ($s+20)),$size)
  $offset+=4096*[Math]::Ceiling($size/4096)
  $stream.Position=$hdr
 }
}
if($parts -ne 3){throw "Unexpected load layout"}
D 1;D 6;Q 0;Q ($base+$mailRva);Q 0;Q 0;Q $mailBytes;Q 4096
$data=$stream.ToArray()

$entry=[BitConverter]::ToUInt64($data,24)
$validEntry=$false
for($j=0;$j -lt 4;$j++){
 $p=64+56*$j
 $offset=[BitConverter]::ToUInt64($data,$p+8)
 $va=[BitConverter]::ToUInt64($data,$p+16)
 $count=[BitConverter]::ToUInt64($data,$p+32)
 $memory=[BitConverter]::ToUInt64($data,$p+40)
 $access=[BitConverter]::ToUInt32($data,$p+4)
 if($offset+$count -gt $data.Length -or $count -gt $memory -or ($va%4096) -ne ($offset%4096)){throw "Invalid ELF program header $j"}
 if($access -eq 5 -and $entry -ge $va -and $entry -lt $va+$count){$validEntry=$true}
}
if(!$validEntry){throw "Missing executable entry"}
[IO.File]::WriteAllBytes("$PWD\EDITOR.ELF",$data)
Set-Content build/editor.inc ('static const unsigned char editorElf[]={' + ($data -join ',') + '};') -Encoding ascii
