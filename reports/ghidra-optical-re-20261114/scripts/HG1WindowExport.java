// Decode bounded candidate windows without inventing function boundaries.
// @category HG1
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.io.BufferedWriter;
import java.util.*;

public class HG1WindowExport extends GhidraScript {
    @Override public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length != 2) throw new IllegalArgumentException("output-directory windows-tsv");
        Path output = Path.of(args[0]);
        Files.createDirectory(output);
        List<String> rows = Files.readAllLines(Path.of(args[1]));
        int instructions = 0, undecoded = 0;
        try (BufferedWriter w = Files.newBufferedWriter(output.resolve("windows.asm.tsv"), StandardCharsets.UTF_8,
                StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE)) {
            w.write("window\tstock_address\trelocated_bytes\tinstruction\tpreviously_defined_function\n");
            for (String row : rows.subList(1, rows.size())) {
                String[] p = row.split("\t");
                Address start = toAddr(Long.decode(p[1]));
                long size = Long.parseLong(p[2]);
                if (size < 4 || size > 4096 || size % 4 != 0) throw new IllegalArgumentException(row);
                AddressSet range = new AddressSet(start, start.add(size - 1));
                for (long offset = 0; offset < size; offset += 4) {
                    Address address = start.add(offset);
                    if (currentProgram.getListing().getInstructionAt(address) == null) {
                        DisassembleCommand command = new DisassembleCommand(address, range, false);
                        command.enableCodeAnalysis(false);
                        command.applyTo(currentProgram, monitor);
                    }
                    monitor.checkCancelled();
                    Instruction i = currentProgram.getListing().getInstructionAt(address);
                    byte[] bytes = new byte[4];
                    currentProgram.getMemory().getBytes(address, bytes);
                    Function f = currentProgram.getFunctionManager().getFunctionContaining(address);
                    String text = i == null ? "<undecoded>" : i.toString().replace('\t',' ').replace('\n',' ');
                    if (i == null) undecoded++; else instructions++;
                    w.write(p[0] + "\t" + address + "\t" + HexFormat.of().formatHex(bytes) + "\t" + text +
                        "\t" + (f == null ? "<unknown>" : f.getName()) + "\n");
                }
            }
        }
        Files.writeString(output.resolve("completion.txt"), "windows="+(rows.size()-1)+"\ninstructions="+instructions+
            "\nundecoded="+undecoded+"\nfunction_boundaries_added=false\n", StandardOpenOption.CREATE_NEW);
        println("Candidate windows decoded: " + instructions + ", undecoded: " + undecoded);
    }
}
