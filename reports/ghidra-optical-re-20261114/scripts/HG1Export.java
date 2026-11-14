// Export selected original-module functions for supervised static analysis.
// @category HG1
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.reloc.Relocation;
import ghidra.program.model.symbol.Reference;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.io.BufferedWriter;
import java.util.*;

public class HG1Export extends GhidraScript {
    private String clean(Object value) {
        return String.valueOf(value).replace('\t', ' ').replace('\r', ' ').replace('\n', ' ');
    }
    private BufferedWriter writer(Path p) throws Exception {
        return Files.newBufferedWriter(p, StandardCharsets.UTF_8,
            StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE);
    }
    @Override public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 2 || args.length > 3) throw new IllegalArgumentException("output-directory selection-file [stock-virtual]");
        boolean stockVirtual = args.length == 3 && args[2].equals("stock-virtual");
        if (args.length == 3 && !stockVirtual) throw new IllegalArgumentException("Unknown address mode");
        Path out = Path.of(args[0]);
        Files.createDirectories(out);
        Set<String> wanted = new LinkedHashSet<>();
        for (String line : Files.readAllLines(Path.of(args[1]))) {
            line = line.trim();
            if (!line.isEmpty() && !line.startsWith("#")) {
                if (!line.matches("[A-Za-z_][A-Za-z0-9_]*")) throw new IllegalArgumentException(line);
                wanted.add(line);
            }
        }
        Map<String, List<Function>> functions = new TreeMap<>();
        try (BufferedWriter w = writer(out.resolve("functions.tsv"))) {
            w.write("name\tanalysis_entry\tbody_bytes\tblock\tblock_offset\n");
            FunctionIterator iter = currentProgram.getFunctionManager().getFunctions(true);
            while (iter.hasNext()) {
                Function f = iter.next();
                functions.computeIfAbsent(f.getName(), k -> new ArrayList<>()).add(f);
                MemoryBlock b = currentProgram.getMemory().getBlock(f.getEntryPoint());
                w.write(clean(f.getName()) + "\t" + f.getEntryPoint() + "\t" +
                    f.getBody().getNumAddresses() + "\t" + (b == null ? "<none>" : clean(b.getName())) +
                    "\t" + (b == null ? "<none>" : Long.toHexString(f.getEntryPoint().subtract(b.getStart()))) + "\n");
            }
        }
        try (BufferedWriter w = writer(out.resolve("blocks.tsv"))) {
            w.write("name\tanalysis_start\tbytes\tinitialized\texecute\n");
            for (MemoryBlock b : currentProgram.getMemory().getBlocks())
                w.write(clean(b.getName()) + "\t" + b.getStart() + "\t" + b.getSize() + "\t" +
                    b.isInitialized() + "\t" + b.isExecute() + "\n");
        }
        Map<String, Integer> relocStatus = new TreeMap<>();
        try (BufferedWriter w = writer(out.resolve("relocations.tsv"))) {
            w.write("analysis_address\tstatus\ttype\tsymbol\n");
            Iterator<Relocation> iter = currentProgram.getRelocationTable().getRelocations();
            while (iter.hasNext()) {
                Relocation r = iter.next();
                relocStatus.merge(r.getStatus().toString(), 1, Integer::sum);
                w.write(r.getAddress() + "\t" + r.getStatus() + "\t" + r.getType() + "\t" + clean(r.getSymbolName()) + "\n");
            }
        }
        DecompInterface decompiler = new DecompInterface();
        int completed = 0, missing = 0;
        try (BufferedWriter index = writer(out.resolve("selected.tsv"));
             BufferedWriter calls = writer(out.resolve("calls.tsv"))) {
            index.write("name\tanalysis_entry\tcompleted\ttimed_out\terror\n");
            calls.write("source\ttarget\ttarget_analysis_entry\texternal\n");
            if (!decompiler.openProgram(currentProgram)) throw new IllegalStateException("Decompiler failed to open program");
            for (String name : wanted) {
                monitor.checkCancelled();
                List<Function> matches = functions.getOrDefault(name, List.of());
                if (matches.size() != 1) {
                    missing++;
                    index.write(name + "\t<none>\tfalse\tfalse\tMatches=" + matches.size() + "\n");
                    continue;
                }
                Function f = matches.get(0);
                DecompileResults r = decompiler.decompileFunction(f, 40, monitor);
                boolean ok = r.decompileCompleted() && r.getDecompiledFunction() != null;
                index.write(name + "\t" + f.getEntryPoint() + "\t" + ok + "\t" + r.isTimedOut() + "\t" + clean(r.getErrorMessage()) + "\n");
                if (ok) {
                    try (BufferedWriter w = writer(out.resolve(name + ".c"))) {
                        w.write("/* Ghidra output for private analysis. Inferred types and control flow require assembly/relocation verification.\n" +
                            " * " + (stockVirtual ? "Address " + f.getEntryPoint() + " preserves the stock kernel virtual address, not the current modern kernel location." :
                            "Analysis address " + f.getEntryPoint() + " is not a stock runtime address.") + " */\n");
                        w.write(r.getDecompiledFunction().getC());
                    }
                    completed++;
                }
                for (Function callee : f.getCalledFunctions(monitor))
                    calls.write(name + "\t" + clean(callee.getName()) + "\t" + callee.getEntryPoint() + "\t" + callee.isExternal() + "\n");
                try (BufferedWriter asm = writer(out.resolve(name + ".asm.tsv"));
                     BufferedWriter refs = writer(out.resolve(name + ".refs.tsv"))) {
                    asm.write("analysis_address\tfunction_offset\trelocated_bytes\tinstruction\n");
                    refs.write("from_analysis_address\tto_analysis_address\ttype\toperand\n");
                    InstructionIterator instructions = currentProgram.getListing().getInstructions(f.getBody(), true);
                    while (instructions.hasNext()) {
                        Instruction i = instructions.next();
                        asm.write(i.getAddress() + "\t" + Long.toHexString(i.getAddress().subtract(f.getEntryPoint())) + "\t" +
                            HexFormat.of().formatHex(i.getBytes()) + "\t" + clean(i) + "\n");
                        for (Reference ref : i.getReferencesFrom())
                            refs.write(ref.getFromAddress() + "\t" + ref.getToAddress() + "\t" + ref.getReferenceType() + "\t" + ref.getOperandIndex() + "\n");
                    }
                }
            }
        } finally { decompiler.dispose(); }
        try (BufferedWriter w = writer(out.resolve("export-complete.txt"))) {
            w.write("program=" + currentProgram.getName() + "\nsha256=" + currentProgram.getExecutableSHA256() +
                "\nlanguage=" + currentProgram.getLanguageID() + "\ncompiler=" + currentProgram.getCompilerSpec().getCompilerSpecID() +
                "\nrequested=" + wanted.size() + "\ncompleted=" + completed + "\nmissing_or_ambiguous=" + missing +
                "\nrelocations=" + clean(relocStatus) + "\naddress_kind=" + (stockVirtual ? "stock_kernel_virtual" : "relocatable_analysis") +
                "\ncurrent_target_runtime_mapping_verified=false\n");
        }
        println("HG1 export completed: " + completed + "/" + wanted.size() + ", missing=" + missing + ", relocation status=" + relocStatus);
    }
}
