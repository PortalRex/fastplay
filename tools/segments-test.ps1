# Checks that the segments of a clip are kept: with two windows on it, after Ctrl+S, and when all of them are deleted.
# It drives hidden, muted test copies (FASTPLAY_TEST=1) with a data folder of their own (FASTPLAY_DATA) and never touches
# the user's segments. ffmpeg has to be on the PATH (for the test clip).
#   powershell -NoProfile -File tools\segments-test.ps1 [-Exe dist\fastplay.exe]
param([string]$Exe = (Join-Path (Split-Path $PSScriptRoot -Parent) 'dist\fastplay.exe'))
$ErrorActionPreference = 'Stop'
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class SegT {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
  [DllImport("user32.dll")] static extern IntPtr SendMessage(IntPtr h, int m, IntPtr w, IntPtr l);
  public static uint Front() { uint p; GetWindowThreadProcessId(GetForegroundWindow(), out p); return p; }
  // What Windows sends (WM_ACTIVATEAPP) when the user goes on to a window of another program, without going there.
  public static bool Use(uint process, string cls) {
    for (var h = FindWindowEx(IntPtr.Zero, IntPtr.Zero, cls, null); h != IntPtr.Zero; h = FindWindowEx(IntPtr.Zero, h, cls, null)) {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p == process) { SendMessage(h, 0x1C, (IntPtr)1, IntPtr.Zero); return true; }
    }
    return false;
  }
}
"@
$work = Join-Path $env:TEMP "fastplay-segments-$([guid]::NewGuid().ToString('N'))"
$clip = Join-Path $work 'clip.mp4'
$copies = @()
$fails = 0

# Opens the clip in Edit mode and waits until its segments and its picture are there.
function Open-Copy {
    $log = Join-Path $work "log-$($script:copies.Count).txt"
    $env:FASTPLAY_TEST = '1'; $env:FASTPLAY_DATA = $work; $env:FASTPLAY_INSTANCE = 'segments'; $env:FASTPLAY_TIMING = $log
    try { $p = Start-Process $Exe -ArgumentList "`"$clip`"", '--edit' -PassThru }
    finally { $env:FASTPLAY_TEST = $env:FASTPLAY_DATA = $env:FASTPLAY_INSTANCE = $env:FASTPLAY_TIMING = $null }
    $copy = [pscustomobject]@{ Process = $p; Log = $log }
    $script:copies += $copy
    foreach ($step in 'edit: media probed', 'first frame') {
        Wait-For { (Test-Path $log) -and (Select-String -Path $log -Pattern $step -Quiet) } "the clip to open ($step)"
    }
    $copy
}
function Wait-For([scriptblock]$done, [string]$what) {
    for ($i = 0; $i -lt 200; $i++) {
        foreach ($c in $script:copies) { if ([SegT]::Front() -eq $c.Process.Id) { throw 'a test copy took the foreground' } }
        if (& $done) { return }
        Start-Sleep -Milliseconds 50
    }
    throw "waited in vain for $what"
}
function Send($copy, [string[]]$commands) {
    foreach ($c in $commands) {
        & (Join-Path $PSScriptRoot 'fpctl.ps1') -ProcessId $copy.Process.Id -Instance segments -Command $c
        Start-Sleep -Milliseconds 250
    }
}
function Use-Copy($copy) {
    if (-not [SegT]::Use([uint32]$copy.Process.Id, 'FastPlay.Main.segments')) { throw 'a test copy has no window' }
    Start-Sleep -Milliseconds 250
}
function Add-Segment($copy, [int]$from, [int]$to) { Send $copy "seek $from", 'edit add', "seek $to", 'edit setend' }
function Close-Copy($copy) {
    Send $copy 'action exit'
    if (-not $copy.Process.WaitForExit(8000)) { throw 'a test copy did not close' }
}
# The segments in whole seconds, such as "1-3 10-20".
function Get-Segments($copy) {
    Send $copy 'editstate'
    $line = (Select-String -Path $copy.Log -Pattern 'edit: active' | Select-Object -Last 1).Line
    ([regex]::Matches($line, '\[([\d.]+)-([\d.]+)( off)?\]') | ForEach-Object {
        '{0:0}-{1:0}' -f [double]$_.Groups[1].Value, [double]$_.Groups[2].Value }) -join ' '
}
function Check-Reopened([string]$what, [string]$expected) {
    $copy = Open-Copy
    $found = Get-Segments $copy
    Close-Copy $copy
    if ($found -ne $expected) { $script:fails++ }
    "{0}  {1,-52} {2}" -f $(if ($found -eq $expected) { 'ok  ' } else { 'FAIL' }), $what, "'$found' (expected '$expected')"
}

New-Item -ItemType Directory $work | Out-Null
Set-Content (Join-Path $work 'fastplay.ini') "[settings]`r`nsingle_instance=1`r`nopen_in_same_window=0" -Encoding ASCII
try {
    ffmpeg -v error -f lavfi -i testsrc2=s=320x240:r=30:d=30 -f lavfi -i sine=d=30 -g 30 -pix_fmt yuv420p $clip
    $unused = Open-Copy; $used = Open-Copy
    Add-Segment $used 4 8
    Close-Copy $used; Close-Copy $unused
    Check-Reopened 'an unused window is closed last' '4-8'

    $older = Open-Copy; $newer = Open-Copy
    Add-Segment $newer 10 20
    Close-Copy $newer
    Send $older 'action edit_mode'
    Close-Copy $older
    Check-Reopened 'an older window goes to View mode, then closes' '4-8 10-20'

    $saved = Open-Copy
    Send $saved 'edit save'
    Add-Segment $saved 22 25
    Close-Copy $saved
    Check-Reopened 'changed after Ctrl+S' '4-8 10-20 22-25'

    $emptied = Open-Copy
    Send $emptied 'edit save', 'edit clear'
    Close-Copy $emptied
    Check-Reopened 'all deleted after Ctrl+S' ''

    $used = Open-Copy; $unused = Open-Copy
    Add-Segment $used 1 3
    Close-Copy $unused; Close-Copy $used
    Check-Reopened 'the used window is closed last' '1-3'

    $first = Open-Copy; $second = Open-Copy
    Add-Segment $first 5 7
    Use-Copy $second
    Add-Segment $second 9 11
    Use-Copy $first
    Add-Segment $first 13 15
    Close-Copy $second; Close-Copy $first
    Check-Reopened 'used by turns' '1-3 5-7 9-11 13-15'

    $viewed = Open-Copy; $other = Open-Copy
    Send $viewed 'action edit_mode'
    Add-Segment $other 17 19
    Send $viewed 'action edit_mode'
    Add-Segment $viewed 21 23
    Close-Copy $other; Close-Copy $viewed
    Check-Reopened 'back in Edit mode after the other window was used' '1-3 5-7 9-11 13-15 17-19 21-23'

    # Another program has the file open, so it can't be written: the segments are saved with the next change.
    $blocked = Open-Copy
    $file = Get-ChildItem (Join-Path $work 'projects') -Filter *.llc | Select-Object -First 1
    $hold = [IO.File]::Open($file.FullName, 'Open', 'Read', 'Read')
    Add-Segment $blocked 25 27
    $hold.Close()
    Close-Copy $blocked
    Check-Reopened 'the saved file was in use for a while' '1-3 5-7 9-11 13-15 17-19 21-23 25-27'
} finally {
    foreach ($c in $copies) { if (-not $c.Process.HasExited) { Stop-Process -Id $c.Process.Id -Force; $c.Process.WaitForExit(5000) | Out-Null } }
    Remove-Item $work -Recurse -Force
}
"$fails failure(s)"
exit [int]($fails -gt 0)
