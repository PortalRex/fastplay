# Checks that the segments of a clip are kept: with two windows on it, after Ctrl+S, when all of them are deleted, and when
# something is wrong with the files they are saved in. It drives hidden, muted test copies (FASTPLAY_TEST=1) with a data
# folder of their own (FASTPLAY_DATA) and never touches the user's segments. ffmpeg has to be on the PATH (for the test clip).
#   powershell -NoProfile -File tools\segments-test.ps1 [-Exe dist\fastplay.exe] [-Part windows|files]
# The two parts can run at the same time.
param([string]$Exe = (Join-Path (Split-Path $PSScriptRoot -Parent) 'dist\fastplay.exe'),
      [ValidateSet('all', 'windows', 'files')][string]$Part = 'all')
$ErrorActionPreference = 'Stop'
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class SegT {
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
  [DllImport("user32.dll")] static extern IntPtr SendMessage(IntPtr h, int m, IntPtr w, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnableWindow(IntPtr h, bool on);
  public static uint Front() { uint p; GetWindowThreadProcessId(GetForegroundWindow(), out p); return p; }
  static IntPtr WindowOf(uint process, string cls) {
    for (var h = FindWindowEx(IntPtr.Zero, IntPtr.Zero, cls, null); h != IntPtr.Zero; h = FindWindowEx(IntPtr.Zero, h, cls, null)) {
      uint p; GetWindowThreadProcessId(h, out p);
      if (p == process) return h;
    }
    throw new Exception("a test copy has no window");
  }
  // What Windows sends (WM_ACTIVATEAPP) when the user goes on to a window of another program, without going there.
  public static void Use(uint process, string cls) { SendMessage(WindowOf(process, cls), 0x1C, (IntPtr)1, IntPtr.Zero); }
  // A window takes no input while one of its dialogs is open.
  public static void SetDialog(uint process, string cls, bool isOpen) { EnableWindow(WindowOf(process, cls), !isOpen); }
}
"@
$work = Join-Path $env:TEMP "fastplay-segments-$([guid]::NewGuid().ToString('N'))"
$instance = "segments$PID"
$clip = Join-Path $work 'clip.mp4'
$copies = @()
$fails = 0

# Opens the clip in Edit mode and waits until its segments and its picture are there.
function Open-Copy {
    $log = Join-Path $work "log-$($script:copies.Count).txt"
    $env:FASTPLAY_TEST = '1'; $env:FASTPLAY_DATA = $work; $env:FASTPLAY_INSTANCE = $instance; $env:FASTPLAY_TIMING = $log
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
        & (Join-Path $PSScriptRoot 'fpctl.ps1') -ProcessId $copy.Process.Id -Instance $instance -Command $c
        Start-Sleep -Milliseconds 250
    }
}
function Use-Copy($copy) {
    [SegT]::Use([uint32]$copy.Process.Id, "FastPlay.Main.$instance")
    Start-Sleep -Milliseconds 250
}
function Set-Dialog($copy, [bool]$isOpen) {
    [SegT]::SetDialog([uint32]$copy.Process.Id, "FastPlay.Main.$instance", $isOpen)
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
function Check([string]$what, [string]$found, [string]$expected) {
    if ($found -ne $expected) { $script:fails++ }
    "{0}  {1,-58} {2}" -f $(if ($found -eq $expected) { 'ok  ' } else { 'FAIL' }), $what, "'$found' (expected '$expected')"
}
function Check-Reopened([string]$what, [string]$expected) {
    $copy = Open-Copy
    $found = Get-Segments $copy
    Close-Copy $copy
    Check $what $found $expected
}
# A clip without segments.
function New-Clip {
    $new = Join-Path $work "clip-$([guid]::NewGuid().ToString('N')).mp4"
    Copy-Item $clip $new
    $script:clip = $new
}
function Get-SavedFile { Get-ChildItem (Join-Path $work 'projects') -Filter *.llc | Sort-Object CreationTime | Select-Object -Last 1 }

function Test-Windows {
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
}

function Test-Files {
    New-Clip
    $asking = Open-Copy; $other = Open-Copy
    Set-Dialog $asking $true
    Add-Segment $other 1 3
    Set-Dialog $asking $false
    Check 'the other window was used while a dialog was open' (Get-Segments $asking) '1-3'
    Set-Dialog $asking $true
    Add-Segment $other 5 7
    Add-Segment $asking 9 11
    Set-Dialog $asking $false
    Check '... and the dialog changed the segments' (Get-Segments $asking) '1-3 9-11 5-7'
    Send $asking 'edit undo', 'edit undo'
    Check '... and that was undone' (Get-Segments $asking) '1-3 5-7'
    Use-Copy $other
    Send $other 'edit clear'
    Use-Copy $asking
    Check 'all deleted in the other window' (Get-Segments $asking) ''
    Close-Copy $asking; Close-Copy $other

    New-Clip
    $first = Open-Copy; $second = Open-Copy
    Add-Segment $first 1 3
    Send $first 'edit save'
    (Get-Item ($clip -replace '\.mp4$', '-proj.llc')).LastWriteTime = (Get-Date).AddHours(1)
    Use-Copy $second
    Add-Segment $second 5 7
    Use-Copy $first
    Add-Segment $first 9 11
    Use-Copy $second
    Add-Segment $second 13 15
    Use-Copy $first
    Add-Segment $first 17 19
    Close-Copy $second; Close-Copy $first
    Check-Reopened 'the clock was set back after Ctrl+S' '1-3 5-7 9-11 13-15 17-19'

    New-Clip
    $open = Open-Copy
    Add-Segment $open 1 3
    Remove-Item (Get-SavedFile).FullName
    Use-Copy $open
    Add-Segment $open 5 7
    Close-Copy $open
    Check-Reopened 'the saved file was deleted meanwhile' '1-3 5-7'

    $open = Open-Copy
    Set-Content (Get-SavedFile).FullName '{ "version": 1, "cutSeg' -Encoding ASCII
    Add-Segment $open 9 11
    Close-Copy $open
    Check-Reopened 'the saved file was damaged meanwhile' '1-3 5-7 9-11'

    # Another program has the file open so that it can't be written: the segments are saved with the next change.
    $blocked = Open-Copy
    $hold = [IO.File]::Open((Get-SavedFile).FullName, 'Open', 'Read', 'Read')
    Add-Segment $blocked 13 15
    $hold.Close()
    Close-Copy $blocked
    Check-Reopened 'the saved file was in use for a while' '1-3 5-7 9-11 13-15'

    # Many programs let others write into a file that they read, but not replace it. Then nothing has to wait.
    $killed = Open-Copy
    $hold = [IO.File]::Open((Get-SavedFile).FullName, 'Open', 'Read', 'ReadWrite')
    Add-Segment $killed 17 19
    Stop-Process -Id $killed.Process.Id -Force
    $killed.Process.WaitForExit(5000) | Out-Null
    $hold.Close()
    Check-Reopened 'killed while another program was reading the file' '1-3 5-7 9-11 13-15 17-19'
}

New-Item -ItemType Directory $work | Out-Null
Set-Content (Join-Path $work 'fastplay.ini') "[settings]`r`nsingle_instance=1`r`nopen_in_same_window=0" -Encoding ASCII
try {
    ffmpeg -v error -f lavfi -i testsrc2=s=320x240:r=30:d=30 -f lavfi -i sine=d=30 -g 30 -pix_fmt yuv420p $clip
    if ($Part -ne 'files') { Test-Windows }
    if ($Part -ne 'windows') { Test-Files }
} finally {
    foreach ($c in $copies) { if (-not $c.Process.HasExited) { Stop-Process -Id $c.Process.Id -Force; $c.Process.WaitForExit(5000) | Out-Null } }
    Remove-Item $work -Recurse -Force
}
"$fails failure(s)"
exit [int]($fails -gt 0)
