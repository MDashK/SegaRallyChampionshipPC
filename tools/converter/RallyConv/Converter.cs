// Converter.cs - the conversion: check the disc's exe, copy the game folder,
// add the Direct3D patch and the mod, encode the CD music to MP3.
using System.Security.Cryptography;
using NAudio.Lame;
using NAudio.Wave;

namespace RallyConv;

public sealed class Converter
{
    /// <summary>SRALLY\RALLY.EXE as pressed on the retail CDs.</summary>
    public static readonly Dictionary<string, string> CdExes = new() {
        ["dc88027e70b4a34f83b6753f52050553"] = "USA",
        ["4a59c82bd8bb4f59667351f6543ae9bf"] = "Europe",
        ["2f2860e0e91102a6cf7c376fbfe6fdcc"] = "Europe (rerelease)",
        ["1892771fe26f38905ea219cffcb57921"] = "Europe v2.11 / Xplosiv",
        ["36cf75ae33869bb06583b26b9002bea5"] = "Japan",
    };
    static readonly Dictionary<string, string> KnownOther = new() {
        ["bdd18610c1e2593882d3d41662994df4"] = "RALLYD3D.EXE of the Direct3D patch",
        ["8cc247a15d40e10b4d300848308ce6cb"] = "the RALLYD3D.EXE this converter makes (already converted)",
        ["972b10890b01c45bc915534208feebc7"] = "a RALLY.EXE changed after the CD (a patch or No-CD change)",
    };
    /// <summary>What the converter makes: the exe the port was built from.</summary>
    public const string PortExe = "RALLYD3D.EXE", PortExeMd5 = "8cc247a15d40e10b4d300848308ce6cb";
    public const string DataDir = "segarallychpc";
    /// <summary>8.3 names the game uses -> the names the discs may give the file</summary>
    static readonly (string, string[])[] Aliases = {
        (@"SCROBJ\VSBEST~1.BMP", new[] { @"SCROBJ\VSBESTLAP.BMP", @"SCROBJ\VSBESTLA.BMP" }),
    };

    public Action<string> Log = _ => { };
    public Action<int, string> Progress = (_, _) => { };   // percent, step
    public int Bitrate = 192;
    public bool Music = true;

    public static string Md5Hex(byte[] d) => Convert.ToHexString(MD5.HashData(d)).ToLowerInvariant();

    /// <summary>Opens the source and checks the exe; returns null when it is not a retail CD's.</summary>
    public GameSource OpenAndCheck(string input, out string md5)
    {
        md5 = null;
        var src = GameSource.Open(input, Log);
        try {
            var exe = src.GameFiles().FirstOrDefault(f => f.Equals(GameSource.ExeName, StringComparison.OrdinalIgnoreCase))
                      ?? throw new FileNotFoundException("The game's exe (" + GameSource.GameDir + "\\" + GameSource.ExeName + ") is not on this disc.");
            md5 = Md5Hex(src.ReadGameFile(exe));
            Log($"{GameSource.ExeName}: md5 {md5}");
            if (CdExes.TryGetValue(md5, out var region)) {
                Log($"Sega Rally Championship PC, {region} CD.");
                src.Region = region;
                return src;
            }
            Log(KnownOther.TryGetValue(md5, out var what)
                ? $"This is {what}. Use the files from the original CD instead."
                : "This is not the RALLY.EXE of a retail Sega Rally Championship CD.");
            src.Dispose();
            return null;
        } catch {
            src.Dispose();
            throw;
        }
    }

    public void Run(GameSource src, string outRoot, CancellationToken ct)
    {
        string dest = Path.Combine(outRoot, "data", DataDir);
        Directory.CreateDirectory(dest);
        var patch = Patch.Load();
        var targets = new HashSet<string>(patch.Select(p => p.Target), StringComparer.OrdinalIgnoreCase);

        // 1. the CD's game folder (RALLY.EXE is not used: the port runs the Direct3D exe;
        //    the files the patch makes are written by step 2)
        var files = src.GameFiles().Where(f => !targets.Contains(f) &&
                        !f.Equals(GameSource.ExeName, StringComparison.OrdinalIgnoreCase)).ToList();
        Log($"Copying {files.Count} game files...");
        for (int i = 0; i < files.Count; i++) {
            ct.ThrowIfCancellationRequested();
            Write(dest, files[i], src.ReadGameFile(files[i]));
            if (i % 25 == 0) Progress(i * 25 / Math.Max(1, files.Count), "Copying game files");
        }

        // 2. the Direct3D patch and the mod: from the disc's files (deltas, copies) or whole
        Log("Adding the Direct3D patch and the mod...");
        var onDisc = src.GameFiles().ToDictionary(f => f, f => f, StringComparer.OrdinalIgnoreCase);
        var cache = new Dictionary<string, (byte[] data, byte[] md5)>(StringComparer.OrdinalIgnoreCase);
        (byte[] data, byte[] md5) Disc(string rel)
        {
            if (!cache.TryGetValue(rel, out var v)) {
                var d = onDisc.TryGetValue(rel, out var real) ? src.ReadGameFile(real) : null;
                cache[rel] = v = (d, d != null ? MD5.HashData(d) : null);
            }
            return v;
        }
        var groups = patch.GroupBy(p => p.Target, StringComparer.OrdinalIgnoreCase).ToList();
        int g = 0, made = 0;
        foreach (var grp in groups) {
            ct.ThrowIfCancellationRequested();
            PatchEntry use = null;
            byte[] input = Array.Empty<byte>();
            foreach (var e in grp) {
                if (e.Whole) { use = e; break; }
                var (d, m) = Disc(e.Source);
                if (d != null && m.AsSpan().SequenceEqual(e.SourceMd5)) { use = e; input = d; break; }
            }
            if (use == null)
                throw new InvalidDataException($"No matching file on the disc for {grp.Key} (from {grp.First().Source}).");
            var data = use.Apply(input);
            Write(dest, use.Target, data);
            made++;
            if (use.Target.Equals(PortExe, StringComparison.OrdinalIgnoreCase))
                Log($"  {PortExe}: ok (md5 {Md5Hex(data)}, from the disc's {GameSource.ExeName})");
            if (++g % 10 == 0) Progress(25 + g * 15 / groups.Count, "Adding the Direct3D patch");
        }
        Log($"  {made} files made, every one checked (md5).");

        // the game asks for some files by their 8.3 name, as Windows installed them;
        // a disc read with its long (Joliet) or ISO names has them under another one
        // (File.Exists is no test: NTFS answers for the 8.3 names it made itself)
        bool Listed(string rel)
        {
            var p = Path.Combine(dest, rel);
            var dir = Path.GetDirectoryName(p);
            return Directory.Exists(dir) && Directory.GetFiles(dir).Any(f =>
                string.Equals(Path.GetFileName(f), Path.GetFileName(p), StringComparison.OrdinalIgnoreCase));
        }
        foreach (var (shortName, others) in Aliases) {
            if (Listed(shortName)) continue;
            var from = others.Where(Listed).Select(o => Path.Combine(dest, o)).FirstOrDefault();
            if (from != null) {
                // renamed (on NTFS the short name is the long-named file's own alias)
                var data = File.ReadAllBytes(from);
                File.Delete(from);
                File.WriteAllBytes(Path.Combine(dest, shortName), data);
                Log($"  {shortName.Replace('\\', '/')}: from {Path.GetFileName(from)}");
            }
            else Log($"WARNING: {shortName} is missing.");
        }
        Progress(40, "Game files ready");

        // 3. the CD music: tracks 2.. as BGM/NN.mp3 (src/runtime/imports_winmm.c)
        var tracks = src.Audio.Where(t => t.Number >= 2).OrderBy(t => t.Number).ToList();
        if (!Music) {
            Log("Music skipped (--no-music).");
        } else if (tracks.Count == 0) {
            Log("WARNING: no CD audio tracks - the game will have no music. Use a BIN/CUE or the CD itself.");
        } else {
            string bgm = Path.Combine(dest, "BGM");
            Directory.CreateDirectory(bgm);
            Log($"Encoding {tracks.Count} music tracks to MP3 ({Bitrate} kbps)...");
            int done = 0;
            var opts = new ParallelOptions { CancellationToken = ct, MaxDegreeOfParallelism = Math.Max(1, Environment.ProcessorCount - 1) };
            Parallel.ForEach(tracks, opts, t => {
                EncodeTrack(t, Path.Combine(bgm, $"{t.Number:00}.mp3"), ct);
                int n = Interlocked.Increment(ref done);
                Log($"  track {t.Number:00}: {t.Sectors / 75 / 60}:{t.Sectors / 75 % 60:00}");
                Progress(40 + n * 60 / tracks.Count, $"Encoding music ({n}/{tracks.Count})");
            });
            if (tracks.Count < 22) Log($"WARNING: the retail CDs have 22 music tracks, this source has {tracks.Count}.");
        }
        File.WriteAllText(Path.Combine(outRoot, "README.txt"),
            "Sega Rally Championship - the game files for the port\r\n" +
            "\r\n" +
            "PS VITA / PS TV: copy the \"data\" folder to the root of ux0: (it merges with the\r\n" +
            "existing ux0:data folder). The game files must end up in ux0:data/" + DataDir + "/.\r\n" +
            "Then install the port's VPK.\r\n" +
            "\r\n" +
            "XBOX 360: copy the CONTENTS of data\\" + DataDir + " into the folder of default.xex\r\n" +
            "(RALLYD3D.EXE, BGM, MODELS, ... next to it). A data\\" + DataDir + " folder beside\r\n" +
            "default.xex works too.\r\n" +
            "\r\n" +
            "WINDOWS: put SegaRallyChPC.exe in this folder, next to \"data\", and run it.\r\n");
        Progress(100, "Done");
    }

    static void Write(string dest, string rel, byte[] data)
    {
        var outp = Path.Combine(dest, rel.Replace('/', Path.DirectorySeparatorChar));
        var dir = Path.GetDirectoryName(outp);
        Directory.CreateDirectory(dir);
        // a differently-cased copy would shadow it on a case-insensitive card
        foreach (var old in Directory.GetFiles(dir))
            if (string.Equals(Path.GetFileName(old), Path.GetFileName(outp), StringComparison.OrdinalIgnoreCase) &&
                !string.Equals(Path.GetFileName(old), Path.GetFileName(outp), StringComparison.Ordinal)) File.Delete(old);
        File.WriteAllBytes(outp, data);
    }

    void EncodeTrack(AudioTrack t, string path, CancellationToken ct)
    {
        var tmp = path + ".part";
        using (var fs = File.Create(tmp))
        using (var w = new LameMP3FileWriter(fs, new WaveFormat(44100, 16, 2), Bitrate)) {
            var buf = new byte[2352 * 64];
            for (long s = 0; s < t.Sectors; ) {
                ct.ThrowIfCancellationRequested();
                int n = t.Read(s, 64, buf);
                if (n <= 0) break;
                w.Write(buf, 0, n * 2352);
                s += n;
            }
        }
        File.Move(tmp, path, true);
    }
}
