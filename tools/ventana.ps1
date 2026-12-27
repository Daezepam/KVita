# Mueve esta consola a la esquina superior derecha del segundo monitor, en una ventana pequena.
# Si solo hay un monitor, no hace nada.
Add-Type -AssemblyName System.Windows.Forms
Add-Type -Namespace KV -Name W -MemberDefinition @'
[DllImport("kernel32.dll")] public static extern System.IntPtr GetConsoleWindow();
[DllImport("user32.dll")] public static extern bool MoveWindow(System.IntPtr h, int x, int y, int w, int ht, bool r);
'@
$s = [System.Windows.Forms.Screen]::AllScreens | Where-Object { -not $_.Primary } | Select-Object -First 1
if ($s) {
    $a = $s.WorkingArea
    $w = 610; $h = 400
    [KV.W]::MoveWindow([KV.W]::GetConsoleWindow(), $a.Right - $w - 20, $a.Top + 40, $w, $h, $true) | Out-Null
}
