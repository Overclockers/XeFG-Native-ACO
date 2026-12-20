// Offline checker for the variable-size street host. Build with .NET Framework
// csc /platform:x64 /r:System.IO.Compression.FileSystem.dll ReplayCheck.cs
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Security.Cryptography;
using System.Text.RegularExpressions;

class ReplayCheck
{
    const string Plugin = "dlssg_to_xefg_intel_is_better.dll";
    static readonly string Home = AppDomain.CurrentDomain.BaseDirectory;
    static readonly string Result = Path.Combine(Home, "results-" + DateTime.Now.ToString("yyyyMMdd-HHmmss-fff"));
    static readonly string Work = Result + "-work";
    static readonly int[] Batches = {0,1,2,3,64,65,66,67,68,69,70,71};
    static bool failed;
#if TAIL_TEST
    static readonly bool TestFusion = true;
#else
    static readonly bool TestFusion = false;
#endif

    static void Report(string line)
    {
        Console.WriteLine(line);
        File.AppendAllText(Path.Combine(Result, "summary.txt"), line + Environment.NewLine);
    }

    static void Require(bool ok, string message)
    {
        if (!ok) throw new InvalidDataException(message);
    }

    static void Stage()
    {
        string runtime = Path.GetFullPath(Path.Combine(Home, "..", "runtime"));
        if (!Directory.Exists(runtime)) runtime = Path.Combine(Home, "runtime");
        Directory.CreateDirectory(Work);
        foreach (string row in File.ReadAllLines(Path.Combine(Home, "inputs.sha256")))
        {
            string[] fields = row.Split(new[]{' '}, StringSplitOptions.RemoveEmptyEntries);
            Require(fields.Length == 2 && Path.GetFileName(fields[1]) == fields[1], "Invalid manifest");
            string file = fields[1];
            string from = file == Plugin || file == "street.exe" ? Home : runtime;
            string copy = Path.Combine(Work, file);
            File.Copy(Path.Combine(from, file), copy);
            using (var stream = File.OpenRead(copy))
            using (var sha = SHA256.Create())
                Require(BitConverter.ToString(sha.ComputeHash(stream)).Replace("-", "").ToLowerInvariant() == fields[0],
                    "File version mismatch: " + file);
        }
        File.Copy(Path.Combine(Home, "inputs.sha256"), Path.Combine(Result, "inputs.sha256"));
    }

    static Dictionary<string,string> Run(string name, int w, int h, int x, int y, int n, string arm, int round = -1)
    {
        bool upstream = arm == "upstream", network = arm == "network", hud = name == "hudless";
        string dll = upstream ? "master.dll" : Plugin;
        bool direct = arm == "direct" || arm == "both", timing = round >= 0;
        bool fusion = arm == "fusion" || arm == "both";
        string label = name + "-" + arm + (timing ? "-time-" + round : "");
        string target = Directory.CreateDirectory(Path.Combine(Result, label)).FullName;
        Report("Running " + label);
        var start = new ProcessStartInfo(Path.Combine(Work, "street.exe"), dll + " " + n +
            (timing ? " 192 walk 16 0 time" : " 8 walk 16 0 verify"));
        start.WorkingDirectory = Work;
        start.UseShellExecute = false;
        start.CreateNoWindow = true;
        var env = start.EnvironmentVariables;
        foreach (string key in env.Keys.Cast<string>().ToArray())
            if (Regex.IsMatch(key, @"^(TEST_|LAB_|STREET_|XEFG_|DLSSG_TO_XEFG_|RTXMFG_|R[456]\d|PICK_|DUMP_)", RegexOptions.IgnoreCase))
                env.Remove(key);
        env["TEST_W"] = w.ToString(); env["TEST_H"] = h.ToString();
        env["TEST_X"] = x.ToString(); env["TEST_Y"] = y.ToString();
        env["TEST_FMT"] = "24";
        env["LAB_COLD"] = env["R611_NOPROBE"] = env["STREET_PROFILE_SPREAD"] = "1";
        env["STREET_PROFILE_OFFSET"] = "0";
        env["STREET_EXTRA_VIEWS"] = timing ? "2" : "0";
        env["TEST_SETTLE_MS"] = upstream ? "4000" : "0";
        bool pixelMotion = w == 2560 && h == 1440 && !hud;
        if (pixelMotion)
        {
            env["LAB_PIXEL_MV"] = env["LAB_PAD"] = "1";
            env["TEST_FLAGS"] = "5";
        }
        if (hud) env["LAB_PAD"] = "1";
        if (direct) env["LAB_DIRECT"] = "1";
        if (!fusion && !hud) env["LAB_NOFUSION"] = "1";
        if (hud) env["LAB_HUD"] = "1";
        if (network) env["DLSSG_TO_XEFG_NAVI31_NETWORK_ONLY"] = "1";
#if LAYOUT_TEST
        env["TEST_PCI"] = "30032";
        if (!upstream) env["XEFG_RDNA3_REPLAY"] = "1";
        const string adapter = "1002:7550", arch = "gfx1201";
#else
        const string adapter = "1002:744c", arch = "gfx1100";
#endif
        int code;
        using (var p = Process.Start(start))
        {
            if (!p.WaitForExit(120000))
            {
                p.Kill();
                p.WaitForExit();
                throw new TimeoutException(label);
            }
            code = p.ExitCode;
        }
        string host = Path.Combine(target, "host.csv"), log = Path.Combine(target, "plugin.log");
        string csv = Path.Combine(Work, "host-only.csv"), trace = Path.Combine(Work, Path.ChangeExtension(dll, ".log"));
        if (File.Exists(csv)) File.Move(csv, host);
        if (File.Exists(trace)) File.Move(trace, log);
        Require(code == 0, label + " host exit " + code + " (requires PCI " + adapter + " and native D3D12)");
        var lines = File.ReadAllLines(host);
        var text = File.ReadAllText(log);
        Require(lines.Last() == "DONE" && lines[0].StartsWith("adapter=" + adapter + " "), label + " adapter or incomplete run");
        Require(lines.Any(s => s.StartsWith("config," + w + "," + h + "," + x + "," + y + "," + n + ",")), label + " geometry");
        Require(!text.Contains("[error]"), label + " plugin error");
        if (!upstream)
        {
            Require(text.Contains(arch + " PAL 740 clear and 792 WMMA 2x2x2 readback passed"), label + " GPU self-test");
            Require(lines.Contains(network ? "ui,ACO: network only" : "ui,Full ACO: active (dedicated)"), label + " inactive");
            Require(text.Contains("directWritten=true") == direct && text.Contains("fused=true") == fusion, label + " unexpected output route");
            if (pixelMotion)
                Require(text.Contains("motionScaleNext=(1,1)") && text.Contains("fmt24 flags5") &&
                    text.Contains("depth " + x + "x" + y + " fmt19") && text.Contains("mv " + x + "x" + y + " fmt34"),
                    label + " depth and motion geometry");
            for (int i = 1; i < n; ++i)
            {
                string phase = "dispatch phase=" + i + "/" + (n - 1) + " ";
                string mask = i == 1 ? "mask=15 expected=15" : "mask=12 expected=12";
                Require(text.Split('\n').Any(s => s.Contains(phase) && s.Contains(mask) && s.Contains("tail=680 ") &&
                    s.Contains(network ? "nativeImages=false" : "feature=746 ") && (network || s.Contains("compose=736 ")) &&
                    s.Contains(direct ? "directWritten=true" : "directWritten=false") &&
                    s.Contains(fusion ? (w == 2560 ? "path=fused-759-plain " : "path=fused-758-plain ") : "fused=false") &&
                    s.Contains(i == 1 ? "flowReused=false" : "flowReused=true")), label + " " + phase);
                Require(!text.Split('\n').Any(s => s.Contains(phase) && s.Contains(mask) &&
                    (s.Contains(direct ? "directWritten=false" : "directWritten=true") ||
                     s.Contains(fusion ? "fused=false" : "fused=true"))), label + " mixed output route");
            }
        }
        if (timing) return null;
        var images = new Dictionary<string,string>();
        foreach (string line in lines.Where(s => s.StartsWith("input,") || s.StartsWith("pix,")))
        {
            int split = line.LastIndexOf(',');
            Require(Regex.IsMatch(line.Substring(split + 1), "^[0-9a-f]{64}$"), "Invalid image digest");
            images.Add(line.Substring(0, split), line.Substring(split + 1));
        }
        Require(images.Count == 12 * (n + (hud ? 4 : 3)), label + " image count");
        foreach (int b in Batches)
        {
            for (int k = 0; k < (hud ? 4 : 3); ++k) Require(images.ContainsKey("input," + b + "," + k), "Missing input");
            for (int k = 0; k < n; ++k) Require(images.ContainsKey("pix," + b + "," + k), "Missing output");
        }
        return images;
    }

    static void Check(string name, int w, int h, int x, int y, int n)
    {
        var reference = Run(name,w,h,x,y,n,"upstream");
        var arms = name == "hudless" ? new[]{"network","full"} :
            TestFusion && ((w == 2560 && h == 1440) || (w == 3840 && h == 2160))
                ? new[]{"full","direct","fusion","both"} : new[]{"network","full","direct"};
        foreach (string arm in arms)
        {
            var images = Run(name,w,h,x,y,n,arm);
            int inputs = 0, cold = 0, steady = 0, stale = 0, real = 0;
            foreach (var item in images)
            {
                string[] key = item.Key.Split(',');
                int b = int.Parse(key[1]), phase = int.Parse(key[2]);
                if (item.Value != reference[item.Key])
                {
                    if (key[0] == "input") ++inputs;
                    else if (b < 4) ++cold;
                    else ++steady;
                    Report("  different " + item.Key);
                }
                if (key[0] != "pix") continue;
                if (phase == n-1 && item.Value != images["input," + b + ",0"]) ++real;
                if (b >= 64 && phase < n-1 && item.Value == images["input,0,0"]) ++stale;
            }
            bool match = inputs + cold + steady + stale + real == 0;
            if (name == "4k" && arm != "network")
                foreach (int b in new[]{66,69})
                {
                    string key = "pix," + b + ",2";
                    Report(key + " matches upstream=" + (images[key] == reference[key]) +
                        " repeats first color=" + (images[key] == images["input,0,0"]));
                }
            failed |= !match;
            Report(String.Format("{0} {1} {2} differences: input={3} cold={4} steady={5} stale={6} real-copy={7}",
                name, arm, match ? "PASS" : "CHECK", inputs, cold, steady, stale, real));
        }
    }

    static void Measure(string name, int w, int h, int x, int y, int n)
    {
        string candidate = TestFusion ? "fusion" : "direct";
        string[] order = {"full",candidate,candidate,"full",candidate,"full","full",candidate};
        var times = new Dictionary<string,List<double>> {{"full",new List<double>()},{candidate,new List<double>()}};
        for (int i = 0; i < order.Length; ++i)
        {
            string arm = order[i];
            Run(name,w,h,x,y,n,arm,i);
            var lines = File.ReadAllLines(Path.Combine(Result,name + "-" + arm + "-time-" + i,"host.csv"));
            double rate = long.Parse(lines.Single(s => s.StartsWith("rate,")).Split(',')[1]);
            Require(rate > 0, "Invalid timestamp frequency");
            var ticks = lines.Where(s => s.StartsWith("ticks,")).Skip(64)
                .Select(s => s.Split(',').Skip(2).Select(long.Parse).ToArray()).ToArray();
            var phases = Enumerable.Range(1,n-1).ToArray();
            Require(ticks.Length == 192 && ticks.All(t => t.Length == 2*n+1 &&
                phases.All(k => t[2*k+1] > t[2*k])), "Invalid timestamps");
            var ms = ticks.Select(t => phases.Sum(k => t[2*k+1]-t[2*k])*1000.0/rate).ToArray();
            times[arm].AddRange(ms);
            Report(String.Format("{0} run {1} GPU ms per pair {2:F4}",arm,i,ms.Average()));
        }
        foreach (var pair in times)
        {
            pair.Value.Sort();
            Report(String.Format("{0} GPU ms per pair mean {1:F4} P95 {2:F4}",name + " " + pair.Key,
                pair.Value.Average(),pair.Value[(int)Math.Ceiling(pair.Value.Count*0.95)-1]));
        }
        Report(String.Format("{0} FG time saved vs full {1:F2}%",candidate,100*(1-times[candidate].Average()/times["full"].Average())));
    }

    static void CheckOtherSizes()
    {
        // 1440p and 4K are already included in the short run.
        int[,] sizes = {
            {1280,720,2}, {1600,900,3}, {1920,1080,4}, {1920,1200,5}, {2560,1080,6},
            {2560,1600,2}, {2880,1620,3}, {2880,1800,4}, {3200,1800,5}, {3440,1440,6},
            {3840,1080,2}, {3840,1600,3}, {5120,1440,4}
        };
        for (int i = 0; i < sizes.GetLength(0); ++i)
        {
            int w = sizes[i,0], h = sizes[i,1];
            Check(w + "x" + h,w,h,(2*w+1)/3,(2*h+1)/3,sizes[i,2]);
        }
    }

    static int Main(string[] args)
    {
        Directory.CreateDirectory(Result);
        try
        {
#if LAYOUT_TEST
            Report("LAYOUT SIMULATION ON GFX1201 ONLY");
#endif
            Require(args.Length == 0 || (args.Length == 1 && args[0] == "--all"), "Usage: Run-Navi31.exe [--all]");
            if (TestFusion) Report("Navi 31 tail fusion test. Full = both off, fusion = tail only, both = tail + direct.");
            Stage();
            // RX 7900 XTX flicker report. Two generated phases per pair.
            if (TestFusion) Check("backrooms-3x",2560,1440,1536,864,3);
            Check("1440p-3x",2560,1440,1280,720,3);
            Check("ready",2560,1440,1280,720,2);
            Check("4k",3840,2160,2560,1440,4);
            Check("hudless",2560,1440,1707,961,3);
            if (args.Length == 1) CheckOtherSizes();
            if (!failed)
            {
                Measure("1440p-3x",2560,1440,1280,720,3);
                Measure("4k",3840,2160,2560,1440,4);
            }
            Report(failed ? "CHECK - timing skipped, disable experimental options" : "PASS - sampled output checks only");
        }
        catch (Exception ex) { failed = true; Report("STOP - " + ex.Message); }
        ZipFile.CreateFromDirectory(Result, Result + ".zip");
        Console.WriteLine(Path.GetFileName(Result) + ".zip");
        return failed ? 1 : 0;
    }
}
