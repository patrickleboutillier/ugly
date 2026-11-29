// java Hello.java: Java using Python and Lua.
import java.util.List;
import java.util.function.BinaryOperator;
import ugly.Foreign;
import ugly.Ugly;

public class Hello {
    public static void main(String[] args) {
        Foreign math = (Foreign)Ugly.module("python", "math");
        System.out.println(math.invoke("sqrt", 16.0));                 // 4.0

        Foreign functools = (Foreign)Ugly.module("python", "functools");
        BinaryOperator<Object> times = (a, b) -> (Long)a * (Long)b;
        System.out.println(functools.invoke("reduce", times, List.of(1L, 2L, 3L)));   // 6: Python calls a Java lambda

        Foreign string = (Foreign)Ugly.module("lua", "string");
        System.out.println(string.invoke("upper", "hello from lua"));  // HELLO FROM LUA
    }
}
