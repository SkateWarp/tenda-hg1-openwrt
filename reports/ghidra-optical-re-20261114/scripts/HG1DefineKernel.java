// Define only independently bounded stock-kernel functions; no firmware execution.
// @category HG1
import ghidra.app.script.GhidraScript;
import ghidra.app.cmd.disassemble.DisassembleCommand;
import ghidra.program.model.address.*;
import ghidra.program.model.symbol.SourceType;
import java.nio.file.*;
import java.util.*;

public class HG1DefineKernel extends GhidraScript {
    @Override public void run() throws Exception {
        List<String> rows = Files.readAllLines(Path.of(getScriptArgs()[0]));
        for (String row : rows.subList(1, rows.size())) {
            String[] p = row.split("\t");
            Address start = toAddr(Long.decode(p[1]));
            long length = Long.parseLong(p[2]);
            if (length < 4 || length % 4 != 0) throw new IllegalArgumentException(row);
            AddressSet body = new AddressSet(start, start.add(length-1));
            currentProgram.getFunctionManager().createFunction(p[0], start, body, SourceType.USER_DEFINED);
        }
        for (String row : rows.subList(1, rows.size())) {
            String[] p = row.split("\t");
            Address start = toAddr(Long.decode(p[1]));
            AddressSet body = new AddressSet(start, start.add(Long.parseLong(p[2])-1));
            DisassembleCommand command = new DisassembleCommand(start, body, true);
            command.enableCodeAnalysis(false);
            if (!command.applyTo(currentProgram, monitor)) throw new IllegalStateException("Disassembly failed: " + p[0]);
        }
        println("Defined and disassembled " + (rows.size()-1) + " bounded stock functions");
    }
}
