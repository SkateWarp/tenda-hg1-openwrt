using System;
using System.Diagnostics;
using System.Reflection;

// This laboratory helper never invokes the archived sender's entry point.
internal static class PreviewProbe {
    static int Main(string[] args) {
        if (args.Length < 2)
            return 2;
        Assembly program = Assembly.LoadFrom(args[1]);
        const BindingFlags flags = BindingFlags.Static | BindingFlags.NonPublic;
        if (args[0] == "legacy" && args.Length == 5) {
            Type type = program.GetType("NativeForward", true);
            bool down = args[2] == "down";
            int lane = int.Parse(args[3]);
            type.GetField("down", flags).SetValue(null, down);
            type.GetField("sourcePort", flags).SetValue(null, (down ? 42019 : 42018) - 2 * lane);
            type.GetField("sid", flags).SetValue(null, int.Parse(args[4]));
            type.GetField("nonce", flags).SetValue(null, (uint)(0x48473100 + lane));
            byte[] template = (byte[])type.GetMethod("MakeTemplate", flags).Invoke(null, new object[] { (uint)0 });
            Console.WriteLine(Convert.ToBase64String(template));
            return 0;
        }
        if (args[0] != "preview" || args.Length < 3 || (args[2] != "--list" && args[2] != "--preview"))
            return 2;
        string[] options = new string[args.Length - 2];
        Array.Copy(args, 2, options, 0, options.Length);
        int result = (int)program.EntryPoint.Invoke(null, new object[] { options });
        foreach (ProcessModule dll in Process.GetCurrentProcess().Modules) {
            if (dll.ModuleName.Equals("wpcap.dll", StringComparison.OrdinalIgnoreCase) ||
                dll.ModuleName.Equals("packet.dll", StringComparison.OrdinalIgnoreCase)) {
                Console.Error.WriteLine("The read-only path loaded a capture library.");
                return 3;
            }
        }
        return result;
    }
}
