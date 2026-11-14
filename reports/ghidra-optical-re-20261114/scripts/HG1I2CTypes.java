// Apply the nine archived I2C ABI signatures to their DAL bodies and wrappers.
// @category HG1
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.data.*;
import ghidra.program.model.symbol.SourceType;
import java.util.*;

public class HG1I2CTypes extends GhidraScript {
    @Override public void run() throws Exception {
        DataType u32 = UnsignedIntegerDataType.dataType;
        DataType ptr = new PointerDataType(u32, currentProgram.getDataTypeManager());
        Map<String, DataType[]> signatures = new LinkedHashMap<>();
        for (String prefix : new String[]{"dal_i2c_", "rtk_i2c_"}) {
            signatures.put(prefix+"init", new DataType[]{u32});
            for (String n : new String[]{"enable_set", "width_set", "clock_set"})
                signatures.put(prefix+n, new DataType[]{u32,u32});
            for (String n : new String[]{"enable_get", "width_get", "clock_get"})
                signatures.put(prefix+n, new DataType[]{u32,ptr});
            signatures.put(prefix+"write", new DataType[]{u32,u32,u32,u32});
            signatures.put(prefix+"read", new DataType[]{u32,u32,u32,ptr});
        }
        int count = 0;
        FunctionIterator iter = currentProgram.getFunctionManager().getFunctions(true);
        while (iter.hasNext()) {
            Function f = iter.next();
            DataType[] types = signatures.get(f.getName());
            if (types == null) continue;
            Parameter[] params = new Parameter[types.length];
            for (int i=0;i<types.length;i++) params[i] = new ParameterImpl("arg"+i,types[i],currentProgram);
            f.setCallingConvention(currentProgram.getCompilerSpec().getDefaultCallingConvention().getName());
            f.setReturnType(IntegerDataType.dataType, SourceType.USER_DEFINED);
            f.replaceParameters(Function.FunctionUpdateType.DYNAMIC_STORAGE_ALL_PARAMS,true,SourceType.USER_DEFINED,params);
            count++;
        }
        if (count != signatures.size()) throw new IllegalStateException("Missing I2C functions");
        println("Applied " + count + " I2C ABI signatures");
    }
}
