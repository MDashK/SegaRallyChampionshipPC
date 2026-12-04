// Seed Ghidra with the function starts pcrecomp's disasm32 recovered, then
// decompile every function, keeping the decompiler's own line breaks.
//
// Ghidra's auto-analysis of RALLYD3D.EXE finds ~1800 functions; disasm32 finds
// ~2900 real starts (handler tables, callbacks and jump-only targets Ghidra
// never follows). The output is for reading only: the build lifts the machine
// code, it does not compile this C.
//
// Usage (headless, see tools/ghidra_decompile.bat):
//   -postScript SeedAndDecompile.java <starts.txt> <out.c>
// starts.txt: one hex address per line ('#' comments allowed).
// @category SegaRally

import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileOptions;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.cmd.function.CreateFunctionCmd;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.*;

import java.io.*;
import java.util.*;

public class SeedAndDecompile extends GhidraScript {

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2) {
            println("usage: SeedAndDecompile.java <starts.txt> <out.c>");
            return;
        }
        List<Long> starts = new ArrayList<>();
        try (BufferedReader r = new BufferedReader(new FileReader(args[0]))) {
            String line;
            while ((line = r.readLine()) != null) {
                line = line.trim();
                int hash = line.indexOf('#');
                if (hash >= 0) line = line.substring(0, hash).trim();
                if (line.isEmpty()) continue;
                if (line.startsWith("0x") || line.startsWith("0X")) line = line.substring(2);
                starts.add(Long.parseLong(line, 16));
            }
        }

        FunctionManager fm = currentProgram.getFunctionManager();
        Listing listing = currentProgram.getListing();
        int created = 0, already = 0, failed = 0;
        for (long s : starts) {
            Address a = toAddr(s);
            if (fm.getFunctionAt(a) != null) { already++; continue; }
            if (listing.getInstructionAt(a) == null) {
                disassemble(a);
            }
            CreateFunctionCmd cmd = new CreateFunctionCmd(a);
            if (cmd.applyTo(currentProgram, monitor)) created++; else failed++;
        }
        println("seed: " + created + " created, " + already + " already, " + failed + " failed");
        analyzeChanges(currentProgram);

        DecompInterface dec = new DecompInterface();
        dec.setOptions(new DecompileOptions());
        dec.toggleCCode(true);
        dec.toggleSyntaxTree(false);
        if (!dec.openProgram(currentProgram)) {
            println("decompiler failed to open program");
            return;
        }
        int ok = 0, bad = 0, n = 0;
        try (PrintWriter out = new PrintWriter(new BufferedWriter(new FileWriter(args[1])))) {
            FunctionIterator it = fm.getFunctions(true);
            while (it.hasNext() && !monitor.isCancelled()) {
                Function f = it.next();
                if (f.isExternal() || f.isThunk()) continue;
                n++;
                out.println("/* ==== " + f.getName() + " @ " + f.getEntryPoint() +
                            " size " + f.getBody().getNumAddresses() + " ==== */");
                try {
                    DecompileResults res = dec.decompileFunction(f, 60, monitor);
                    if (res != null && res.decompileCompleted() && res.getDecompiledFunction() != null) {
                        out.println(res.getDecompiledFunction().getC());
                        ok++;
                    } else {
                        out.println("/* decompile failed: " +
                                    (res == null ? "null" : res.getErrorMessage()) + " */");
                        bad++;
                    }
                } catch (Exception e) {
                    out.println("/* decompile exception: " + e + " */");
                    bad++;
                }
                if (n % 250 == 0) println("decompiled " + n + " (" + bad + " failed)");
            }
        }
        dec.dispose();
        println("done: " + ok + " ok, " + bad + " failed -> " + args[1]);
    }
}
