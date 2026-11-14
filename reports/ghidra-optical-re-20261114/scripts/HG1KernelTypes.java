// Explicit ABI parameters independently checked in the SDK contract and stock assembly.
// @category HG1
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.data.*;
import ghidra.program.model.symbol.SourceType;
import java.util.*;

public class HG1KernelTypes extends GhidraScript {
    @Override public void run() throws Exception {
        DataType u32 = UnsignedIntegerDataType.dataType;
        DataType ptr = new PointerDataType(u32, currentProgram.getDataTypeManager());
        Map<String, DataType[]> signatures = new LinkedHashMap<>();
        for (String prefix : new String[]{"gpio_", "rtk_gpio_"}) {
            signatures.put(prefix + "init", new DataType[]{});
        }
        for (String name : new String[]{"gpio_data_set", "gpio_direction_set", "gpio_enable_set",
                "rtk_gpio_databit_set", "rtk_gpio_mode_set", "rtk_gpio_state_set", "bsp_gpio_config"})
            signatures.put(name, new DataType[]{u32, u32});
        for (String name : new String[]{"gpio_data_get", "gpio_direction_get", "gpio_enable_get",
                "rtk_gpio_databit_get", "rtk_gpio_mode_get", "rtk_gpio_state_get"})
            signatures.put(name, new DataType[]{u32, ptr});
        signatures.put("ioal_socMem32_write", new DataType[]{ptr,u32});
        signatures.put("ioal_socMem32_read", new DataType[]{ptr,ptr});
        FunctionIterator iter = currentProgram.getFunctionManager().getFunctions(true);
        int count = 0;
        while (iter.hasNext()) {
            Function f = iter.next();
            DataType[] types = signatures.get(f.getName());
            if (types == null) continue;
            Parameter[] params = new Parameter[types.length];
            for (int i = 0; i < types.length; i++)
                params[i] = new ParameterImpl("arg" + i, types[i], currentProgram);
            f.setCallingConvention(currentProgram.getCompilerSpec().getDefaultCallingConvention().getName());
            f.setReturnType(IntegerDataType.dataType, SourceType.USER_DEFINED);
            f.replaceParameters(Function.FunctionUpdateType.DYNAMIC_STORAGE_ALL_PARAMS, true, SourceType.USER_DEFINED, params);
            count++;
        }
        if (count != signatures.size()) throw new IllegalStateException("Missing typed functions");
        println("Applied " + count + " explicit ABI signatures");
    }
}
