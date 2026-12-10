param(
    [Parameter(Mandatory = $true)]
    [ValidatePattern('^COM[0-9]+$')]
    [string]$Port
)

$ErrorActionPreference = 'Stop'
$serial = [IO.Ports.SerialPort]::new($Port, 460800)
$serial.ReadTimeout = 6000
$serial.WriteTimeout = 2000
$serial.ReadBufferSize = 65536
$buffer = [byte[]]::new(8192)
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$output = Join-Path $PSScriptRoot "rekaman-$stamp.bin"
$partial = "$output.partial"

Add-Type -TypeDefinition @'
public static class CaptureHash {
    public static uint OfFile(string path) {
        uint hash = 2166136261U;
        foreach (byte value in System.IO.File.ReadAllBytes(path)) {
            hash = unchecked((hash ^ value) * 16777619U);
        }
        return hash;
    }
}
'@

function Copy-SerialBytes([int]$Count, [IO.Stream]$Destination) {
    while ($Count -gt 0) {
        $read = $serial.Read($buffer, 0, [Math]::Min($Count, $buffer.Length))
        $Destination.Write($buffer, 0, $read)
        $Count -= $read
    }
}

try {
    $serial.Open()
    Start-Sleep -Seconds 2
    $serial.DiscardInBuffer()
    $serial.Write('r')
    $header = New-Object 'System.Collections.Generic.List[byte]'
    do {
        $byte = $serial.ReadByte()
        $header.Add([byte]$byte)
    } while ($byte -ne 10 -and $header.Count -lt 256)
    $reply = [Text.Encoding]::ASCII.GetString($header.ToArray()).Trim()
    if ($reply -ne 'ACOUSTIC3') {
        throw "ESP32 belum mengirim header rekaman. Pastikan sketch ValidasiADC terbaru sudah di-upload. Balasan: $reply"
    }
    $file = [IO.File]::Open($partial, [IO.FileMode]::CreateNew)
    try {
        Write-Host 'Kalibrasi 100 detik. Diamkan ruangan.'
        Copy-SerialBytes 4000004 $file
        for ($trial = 1; $trial -le 5; ++$trial) {
            Write-Host "Percobaan $trial/5. Siapkan kunci."
            Copy-SerialBytes 120000 $file # tiga detik sebelum isyarat
            Write-Host 'SEKARANG: goyangkan kunci satu kali.'
            Copy-SerialBytes 280004 $file # sisa sampel + indeks deteksi ESP32
        }
        $end = [IO.MemoryStream]::new()
        try {
            Copy-SerialBytes 8 $end
            $footer = $end.ToArray()
            if ([Text.Encoding]::ASCII.GetString($footer, 4, 4) -ne 'DONE') {
                throw 'ESP32 tidak mengonfirmasi akhir rekaman.'
            }
            $expectedHash = [BitConverter]::ToUInt32($footer, 0)
        } finally { $end.Dispose() }
    } finally { $file.Dispose() }
    if ([CaptureHash]::OfFile($partial) -ne $expectedHash) {
        throw 'Rekaman gagal verifikasi. Data serial berubah saat diterima.'
    }
    Move-Item -LiteralPath $partial -Destination $output
    Write-Host "Rekaman lengkap: $output"
} catch [TimeoutException] {
    throw "Data dari $Port berhenti. Cek port, sketch ValidasiADC, serta kabel USB. File .partial tidak siap dianalisis."
} finally {
    $serial.Dispose()
}
