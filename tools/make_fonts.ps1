# Renders the app's fonts from Google Sans (SIL Open Font License) into assets\fonts\*.fnt, one file per size, hinted
# for whole pixels. Usage: make_fonts.ps1 -Ttf <folder with GoogleSans-Regular/SemiBold/Bold.ttf, from Google Fonts,
# and MaterialIcons-Regular.ttf>
param([Parameter(Mandatory)][string]$Ttf, [string]$Only, [string]$Family = "GoogleSans") # -Family: the files' name before the weight # -Only semi48: just that sheet
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System; using System.Collections.Generic; using System.Drawing; using System.Drawing.Imaging;
using System.Drawing.Text; using System.IO; using System.Runtime.InteropServices;
public static class FontSheet {
  static List<object> Keep = new List<object>();
  static void Be16(BinaryWriter w, int v) { w.Write((byte)(v >> 8)); w.Write((byte)v); }
  public static void Make(string ttf, int px, string chars, string output) {
    var fonts = new PrivateFontCollection(); Keep.Add(fonts); fonts.AddFontFile(ttf);   // freeing it early crashes GDI+
    var family = fonts.Families[0];
    var style = family.IsStyleAvailable(FontStyle.Regular) ? FontStyle.Regular : FontStyle.Bold;
    var font = new Font(family, px, style, GraphicsUnit.Pixel);
    var format = (StringFormat)StringFormat.GenericTypographic.Clone();
    format.FormatFlags |= StringFormatFlags.MeasureTrailingSpaces;
    int line = (int)Math.Ceiling(px * 1.25), pad = px / 2 + 4, cell = px * 2 + pad * 2;
    int sheetW = 1024; while (sheetW < px * 12) sheetW *= 2;
    var rows = new List<byte[]>(); int x = 0, y = 0, rowH = 0;
    var glyphs = new List<int[]>();
    var sheet = new byte[sheetW * 4096];
    var bmp = new Bitmap(cell, cell, PixelFormat.Format32bppArgb);
    var g = Graphics.FromImage(bmp);
    g.TextRenderingHint = TextRenderingHint.AntiAliasGridFit;
    var raw = new byte[cell * cell * 4];
    var ordered = chars.ToCharArray(); Array.Sort(ordered);   // the app searches them by halving
    // Capitals start where Segoe UI's did (0.379 of the size), which the screens are laid out around.
    int shift = 0;
    g.Clear(Color.Black);
    g.DrawString("H", font, Brushes.White, pad, pad, format);
    for (int j = 0; j < cell && shift == 0; j++)
      for (int i = 0; i < cell; i++)
        if (bmp.GetPixel(i, j).G > 127) { shift = (int)Math.Round(px * 0.379) - (j - pad); break; }
    foreach (char c in ordered) {
      g.Clear(Color.Black);
      g.DrawString(c.ToString(), font, Brushes.White, pad, pad, format);
      int advance = (int)Math.Round(g.MeasureString(c.ToString(), font, new PointF(0, 0), format).Width);
      var data = bmp.LockBits(new Rectangle(0, 0, cell, cell), ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
      Marshal.Copy(data.Scan0, raw, 0, raw.Length); bmp.UnlockBits(data);
      int x0 = cell, y0 = cell, x1 = 0, y1 = 0;
      for (int j = 0; j < cell; j++) for (int i = 0; i < cell; i++)
        if (raw[(j * cell + i) * 4 + 1] > 2) { if (i < x0) x0 = i; if (i >= x1) x1 = i + 1; if (j < y0) y0 = j; if (j >= y1) y1 = j + 1; }
      int w = Math.Max(0, x1 - x0), h = Math.Max(0, y1 - y0);
      if (x + w + 1 > sheetW) { x = 0; y += rowH + 1; rowH = 0; }
      for (int j = 0; j < h; j++) for (int i = 0; i < w; i++)
        sheet[(y + j) * sheetW + x + i] = raw[((y0 + j) * cell + x0 + i) * 4 + 1];
      glyphs.Add(new int[] { c, x, y, w, h, w == 0 ? 0 : x0 - pad, h == 0 ? 0 : y0 - pad + shift, advance });
      x += w + 1; rowH = Math.Max(rowH, h);
    }
    int sheetH = (y + rowH + 31) / 32 * 32;
    using (var writer = new BinaryWriter(File.Create(output))) {   // big-endian, for the console
      writer.Write(new byte[] { (byte)'P', (byte)'B', (byte)'F', (byte)'1' });
      Be16(writer, line); Be16(writer, sheetW); Be16(writer, sheetH); Be16(writer, glyphs.Count);
      foreach (var glyph in glyphs) foreach (var v in glyph) Be16(writer, v);
      writer.Write(sheet, 0, sheetW * sheetH);
    }
  }
}
'@
$big = -join ((@(32) + (48..57) + (65..90)) | ForEach-Object { [char]$_ })
$chars = -join ((32..126) + (160..383) + @(0x2013, 0x2014, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x25CF) |
    ForEach-Object { [char]$_ })
$out = Join-Path (Split-Path -Parent $PSScriptRoot) "assets\fonts"
New-Item -ItemType Directory -Force $out | Out-Null
foreach ($f in @(@("regular24", "Regular", 24), @("regular28", "Regular", 28), @("semi30", "SemiBold", 30),
        @("semi36", "SemiBold", 36), @("semi48", "SemiBold", 48), @("semi64", "SemiBold", 64), @("bold96", "Bold", 96), @("bold150", "Bold", 150))) {
    if ($Only -and $f[0] -ne $Only) { continue }
    $set = if ($f[2] -ge 96) { $big } else { $chars }   # the large sizes only show codes and initials
    if ($f[0] -eq "semi48") { $set += -join ((0x370..0x3FF) + (0x400..0x45F) + @(0x266A, 0x266B) | ForEach-Object { [char]$_ }) } # subtitles
    $file = Join-Path $Ttf "$Family-$($f[1]).ttf"
    [FontSheet]::Make($file, $f[2], $set, "$out\$($f[0]).fnt")
}
# Google's Material Icons (Apache-2.0): home, movie, tv, music_video, search, settings, play_arrow, replay,
# check_circle, remove_circle_outline
$icons = -join (@(0xE88A, 0xE02C, 0xE333, 0xE063, 0xE8B6, 0xE8B8, 0xE037, 0xE042, 0xE86C, 0xE15D, 0xE034, 0xE045, 0xE044, 0xE01C, 0xE5D3, 0xE879, 0xE7FD, 0xE875, 0xE04A, 0xE8F5, 0xE88E, 0xE043, 0xE040, 0xE03D, 0xE1B8, 0xE019) | ForEach-Object { [char]$_ })
if (-not $Only -or $Only -eq "icons40") {
[FontSheet]::Make((Join-Path $Ttf "MaterialIcons-Regular.ttf"), 40, $icons, "$out\icons40.fnt")
}
Get-ChildItem $out | Select-Object Name, Length
