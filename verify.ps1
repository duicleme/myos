param([int]$Port, [string]$Esp, [string]$Tag)
$ErrorActionPreference='Stop'
$q=(Get-Command qemu-system-x86_64).Source
$share=Join-Path (Split-Path $q) share
Copy-Item -LiteralPath (Join-Path $share 'edk2-i386-vars.fd') -Destination "build/$Tag-vars.fd"
$disk=[IO.File]::Create((Join-Path (Get-Location) 'build/pci-test-nvme.img'))
$disk.SetLength(16777216)
$disk.Dispose()
$a='-machine q35 -m 256 -display none -serial none -no-reboot -monitor tcp:127.0.0.1:'+$Port+',server,nowait -drive "if=pflash,format=raw,readonly=on,file='+(Join-Path $share 'edk2-x86_64-code.fd')+'" -drive if=pflash,format=raw,file=build/'+$Tag+'-vars.fd -device qemu-xhci -drive if=none,id=nvme0,format=raw,file=build/pci-test-nvme.img -device nvme,drive=nvme0,serial=PCI_TEST -drive if=none,id=esp,readonly=on,format=raw,file=fat:'+$Esp+' -device usb-storage,drive=esp'
$vm=Start-Process -FilePath $q -ArgumentList $a -WindowStyle Hidden -PassThru -RedirectStandardError "build/$Tag.stderr"
try {
 Start-Sleep -Seconds 34
 if($vm.HasExited){throw "QEMU exited before capture. $(Get-Content "build/$Tag.stderr" -Raw)"}
 $c=[Net.Sockets.TcpClient]::new('127.0.0.1',$Port)
 $wr=[IO.StreamWriter]::new($c.GetStream())
 $wr.AutoFlush=$true
 foreach($key in 'a','z','spc','1','2','backspace','3','ret'){
    if ($key -eq 'ret') {
        $wr.WriteLine("screendump build/$Tag-input.ppm")
        Start-Sleep -Milliseconds 500
    }
    $wr.WriteLine("sendkey $key 60")
    Start-Sleep -Milliseconds 300
 }
 foreach($op in "screendump build/$Tag-start.ppm","mouse_move 60 30","mouse_button 4","mouse_button 0","screendump build/$Tag-move.ppm","mouse_button 1","mouse_button 0"){
    $wr.WriteLine($op)
    Start-Sleep -Milliseconds 400
 }
 Start-Sleep -Seconds 3
 $wr.WriteLine("screendump build/$Tag.ppm")
 Start-Sleep -Milliseconds 1500
 $wr.WriteLine('quit')
 $c.Dispose()
} finally {if(!$vm.WaitForExit(2000)){Stop-Process -Id $vm.Id}}
$b=[IO.File]::ReadAllBytes((Get-Item "build/$Tag.ppm").FullName)
$m=[regex]::Match([Text.Encoding]::ASCII.GetString($b,0,100),'^P6\s+(\d+)\s+(\d+)\s+255\n')
if(!$m.Success){throw 'Invalid PPM'}
$w=[int]$m.Groups[1].Value
$h=[int]$m.Groups[2].Value
$font=@{}
foreach($g in [regex]::Matches((Get-Content font.c -Raw), "\{([0-9, ]+)\}, /\* (\d+) \*/")){
 $font[[string][char][int]$g.Groups[2].Value]=$g.Groups[1].Value.Split(',')
}
$z=if($w -ge 2160 -and $h -ge 1440){4}elseif($w -ge 1620 -and $h -ge 900){3}else{2}
$px=[int][Math]::Floor(($w-188*$z)/2)
$py=[int][Math]::Floor(($h-165*$z)/2)
function Matches-Text($str,$row,$foreground=0xdcecf5){
 for($j=0;$j -lt $str.Length;$j++){
  for($y=0;$y -lt 7;$y++){
   for($x=0;$x -lt 5;$x++){
    $p=$m.Length+3*(($py+$z*(6+9*$row+$y))*$w+$px+$z*(14+6*$j+$x))
    $expected=if($str[$j] -ne ' ' -and (([int]$font[[string]$str[$j]][$y]) -band (16 -shr $x))){$foreground}else{0x15283d}
    $actual=([int]$b[$p] -shl 16) -bor ([int]$b[$p+1] -shl 8) -bor $b[$p+2]
    if($actual -ne $expected){return $false}
   }
  }
 }
 return $true
}

$final=$b
$b=[IO.File]::ReadAllBytes((Get-Item "build/$Tag-input.ppm").FullName)
if (!(Matches-Text 'INPUT   AZ 13_ ' 16 0x76f0d7)) {throw 'Keyboard mismatch'}
$py=[int][Math]::Floor(($h-48*$z)/2)
$px=[int][Math]::Floor(($w-176*$z)/2)
$x0=[int][Math]::Floor($w/4)
$y0=[int][Math]::Floor($h/4)
function RGB($xx,$yy) {
 $off=$m.Length+3*($yy*$w+$xx)
 return ([int]$b[$off]*65536+[int]$b[$off+1]*256+[int]$b[$off+2])
}
foreach($stage in 'start','move'){
 $b=[IO.File]::ReadAllBytes((Get-Item "build/$Tag-$stage.ppm").FullName)
 if (!(Matches-Text 'MOVE MOUSE THEN LEFT CLICK' 3 0x76f0d7)) {throw "Prompt missing at $stage"}
 if($stage -eq 'start'){
    if((RGB ($x0+1) ($y0+2)) -ne 0xffffff){throw 'Cursor missing'}
 } else {
    if((RGB ($x0+61) ($y0+32)) -ne 0xffffff){throw 'Movement mismatch'}
    for($i=0;$i -lt 12;$i++){for($j=0;$j -lt 16;$j++){
      if((RGB ($x0+$i) ($y0+$j)) -ne 0x080f1d){throw 'Cursor trail'}
    }}
 }
}
$b=$final
$scale=if($h -ge 330 -and $w -ge 600){$z}else{1}
$rh=9*$scale
function Matches-PciTitle($str) {
 for($j=0;$j -lt $str.Length;$j++){
  for($y=0;$y -lt 7;$y++){
   for($x=0;$x -lt 5;$x++){
    $expected=if($str[$j] -ne ' ' -and (([int]$font[[string]$str[$j]][$y]) -band (16 -shr $x))){0x76f0d7}else{0x080f1d}
    if((RGB (($j*6+$x)*$scale) ($y*$scale)) -ne $expected){return $false}
   }
  }
 }
 return $true
}
if(!(Matches-PciTitle '12 PCI PCIE SEARCH')){throw 'PCI screen missing after left click'}
'Verified keyboard, cursor motion, background restoration and PCI screen entry'


