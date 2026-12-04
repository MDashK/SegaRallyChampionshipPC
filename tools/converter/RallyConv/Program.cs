namespace RallyConv;

static class Program
{
    [STAThread]
    static int Main(string[] args)
    {
        // RallyConv.exe --cli <input> <output> [--no-music]: no window (testing / scripts)
        if (args.Length >= 3 && args[0] == "--cli") {
            var conv = new Converter { Log = Console.WriteLine, Music = !args.Contains("--no-music") };
            try {
                using var src = conv.OpenAndCheck(args[1], out _);
                if (src == null) return 2;
                Console.WriteLine("Source: " + src.Description);
                conv.Run(src, args[2], CancellationToken.None);
                return 0;
            } catch (Exception e) {
                Console.WriteLine("ERROR: " + e.Message);
                return 1;
            }
        }
        ApplicationConfiguration.Initialize();
        Application.Run(new MainForm());
        return 0;
    }
}
