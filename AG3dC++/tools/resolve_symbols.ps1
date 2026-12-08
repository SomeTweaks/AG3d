param(
    [Parameter(Mandatory = $true)][string]$Exe,
    [Parameter(Mandatory = $true)][string]$Pdb,
    [Parameter(Mandatory = $true)][string]$Rvas
)

$ErrorActionPreference = 'Stop'

$src = @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;

public static class Symbols
{
    const int MAX_SYM_NAME = 512;

    [DllImport("dbghelp.dll", SetLastError = true, CharSet = CharSet.Ansi)]
    static extern bool SymInitialize(IntPtr hProcess, string path, bool invade);

    [DllImport("dbghelp.dll", SetLastError = true)]
    static extern bool SymFromAddr(IntPtr hProcess, ulong address,
        out uint displacement, out IntPtr symbol);

    [DllImport("dbghelp.dll", SetLastError = true)]
    static extern bool SymCleanup(IntPtr hProcess);

    [DllImport("kernel32.dll")]
    static extern IntPtr GetCurrentProcess();

    public static List<string> Resolve(string pdbPath, ulong[] addresses)
    {
        var lines = new List<string>();
        IntPtr process = GetCurrentProcess();
        if (!SymInitialize(process, pdbPath, false))
        {
            lines.Add("SymInitialize failed: " + Marshal.GetLastWin32Error());
            return lines;
        }
        int bufferSize = 4 + MAX_SYM_NAME + 8;
        IntPtr buffer = Marshal.AllocHGlobal(bufferSize);
        for (int i = 0; i < bufferSize; i++)
            Marshal.WriteByte(buffer, i, 0);
        Marshal.WriteInt32(buffer, 0, 4 + MAX_SYM_NAME);
        foreach (ulong address in addresses)
        {
            uint displacement = 0;
            IntPtr symbol = IntPtr.Zero;
            bool ok = SymFromAddr(process, address, out displacement, out symbol);
            if (ok && symbol != IntPtr.Zero)
            {
                string name = Marshal.PtrToStringAnsi(symbol + 4);
                lines.Add(string.Format("0x{0:X}: {1}+0x{2:X}", address, name,
                    displacement));
            }
            else
            {
                lines.Add(string.Format("0x{0:X}: <no symbol> ({1})", address,
                    Marshal.GetLastWin32Error()));
            }
        }
        Marshal.FreeHGlobal(buffer);
        SymCleanup(process);
        return lines;
    }
}
'@

Add-Type -TypeDefinition $src -Language CSharp

$addresses = @()
foreach ($rva in ($Rvas -split ',')) {
    $text = $rva.Trim()
    if ($text.StartsWith('0x')) { $text = $text.Substring(2) }
    $addresses += [uint64]("0x" + $text)
}

[Symbols]::Resolve($Pdb, [uint64[]]$addresses) | ForEach-Object { Write-Output $_ }
