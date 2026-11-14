// Private relocation validation; no target firmware execution.
// @category HG1
import ghidra.app.script.GhidraScript;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.Symbol;
import ghidra.program.model.symbol.SymbolIterator;
import java.nio.file.*;
import java.nio.charset.StandardCharsets;
import java.io.BufferedWriter;

public class HG1MemoryExport extends GhidraScript {
    @Override public void run() throws Exception {
        Path out = Path.of(getScriptArgs()[0]);
        Files.createDirectories(out);
        try (BufferedWriter w = Files.newBufferedWriter(out.resolve("blocks.tsv"), StandardCharsets.UTF_8,
                StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE)) {
            w.write("index\tname\tstart\tbytes\tinitialized\n");
            int index = 0;
            for (MemoryBlock b : currentProgram.getMemory().getBlocks()) {
                monitor.checkCancelled();
                w.write(index + "\t" + b.getName() + "\t" + b.getStart() + "\t" + b.getSize() + "\t" + b.isInitialized() + "\n");
                if (b.isInitialized()) {
                    byte[] data = new byte[(int)b.getSize()];
                    int n = b.getBytes(b.getStart(), data);
                    if (n != data.length) throw new IllegalStateException("Short memory read");
                    Files.write(out.resolve(index + ".bin"), data, StandardOpenOption.CREATE_NEW);
                }
                index++;
            }
        }
        try (BufferedWriter w = Files.newBufferedWriter(out.resolve("symbols.tsv"), StandardCharsets.UTF_8,
                StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE)) {
            w.write("name\taddress\ttype\texternal\n");
            SymbolIterator iter = currentProgram.getSymbolTable().getAllSymbols(true);
            while (iter.hasNext()) {
                Symbol s = iter.next();
                w.write(s.getName().replace('\t',' ') + "\t" + s.getAddress() + "\t" + s.getSymbolType() + "\t" + s.isExternal() + "\n");
            }
        }
        println("HG1 private memory export complete");
    }
}
