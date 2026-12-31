# Puts an .ico file into a Windows program, as its icon number 1: set-icon.ps1 PROGRAM ICON
param([string]$program, [string]$icon)
$ErrorActionPreference = "Stop"
Add-Type -Namespace Mg -Name Res -MemberDefinition @'
[DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] public static extern IntPtr BeginUpdateResourceW(string file, bool clear);
[DllImport("kernel32", SetLastError = true)] public static extern bool UpdateResourceW(IntPtr h, IntPtr type, IntPtr name, ushort language, byte[] data, uint size);
[DllImport("kernel32", SetLastError = true)] public static extern bool EndUpdateResourceW(IntPtr h, bool discard);
'@
$exe = (Resolve-Path $program).Path
$b = [IO.File]::ReadAllBytes((Resolve-Path $icon).Path)
$n = [BitConverter]::ToUInt16($b, 4)
# The list of sizes is the same in a program, except that each ends in a number instead of a place in the file.
$list = New-Object IO.MemoryStream
$list.Write($b, 0, 6)
$pictures = for ($i = 0; $i -lt $n; $i++) {
    $at = 6 + 16 * $i
    $list.Write($b, $at, 12); $list.Write([BitConverter]::GetBytes([uint16]($i + 1)), 0, 2)
    $size = [BitConverter]::ToUInt32($b, $at + 8); $from = [BitConverter]::ToUInt32($b, $at + 12)
    , [byte[]]$b[$from..($from + $size - 1)]
}
# A virus scanner may still be reading the new program.
for ($try = 1; ; $try++) {
    $h = [Mg.Res]::BeginUpdateResourceW($exe, $false)
    $ok = $h -ne [IntPtr]::Zero
    if ($ok) {
        for ($i = 0; $i -lt $n; $i++) { $ok = [Mg.Res]::UpdateResourceW($h, 3, $i + 1, 1033, $pictures[$i], $pictures[$i].Length) -and $ok }
        $all = $list.ToArray()
        $ok = [Mg.Res]::UpdateResourceW($h, 14, 1, 1033, $all, $all.Length) -and $ok
        $ok = [Mg.Res]::EndUpdateResourceW($h, -not $ok) -and $ok
    }
    if ($ok) { break }
    if ($try -eq 10) { throw "could not put the icon in $exe" }
    Start-Sleep 1
}
