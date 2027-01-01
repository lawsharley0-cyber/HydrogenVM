import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.TreeSet;
import java.util.stream.Stream;

/**
 * Writes the code that runs the compiled tests: for each test class a class T0, T1… with a number for each of its tests
 * (so that running them needs no reflection in the engine) and an activity A0, A1… that runs them all.
 * java Generate classes out tests.txt [Class.test that is left out]…
 */
public class Generate {
    public static void main(String[] args) throws Exception {
        final Path classes = Paths.get(args[0]).toRealPath(), out = Paths.get(args[1]);
        final Set<String> without = new HashSet<>(Arrays.asList(args).subList(3, args.length));
        final Class<?> testCase = Class.forName("junit.framework.TestCase");
        final List<String> names = new ArrayList<>(), list = new ArrayList<>();
        try (Stream<Path> files = Files.walk(classes)) {
            files.map(file -> classes.relativize(file).toString()).filter(file -> file.endsWith("Test.class") && !file.contains("$") && !file.contains("testframework"))
                 .forEach(file -> names.add(file.substring(0, file.length() - 6).replace('/', '.')));
        }
        Collections.sort(names);
        for (String name : names) {
            final Class<?> type = Class.forName(name, false, Generate.class.getClassLoader());
            if (Modifier.isAbstract(type.getModifiers()) || !testCase.isAssignableFrom(type)) continue;
            final TreeSet<String> tests = new TreeSet<>();
            for (Method m : type.getMethods())   // those that write objects to a file need java.io.ObjectOutputStream, which the engine has not
                if (m.getName().startsWith("test") && m.getParameterCount() == 0 && !m.getName().matches(".*[sS]erializ.*") && !without.contains(type.getSimpleName() + "." + m.getName()))
                    tests.add(m.getName());
            if (tests.isEmpty()) continue;
            boolean plain = true;
            try {
                type.getConstructor();
            } catch (NoSuchMethodException takesName) {
                plain = false;
            }
            final int n = list.size();
            final StringBuilder cases = new StringBuilder(), texts = new StringBuilder();
            int i = 0;
            for (String test : tests) {
                texts.append('"').append(test).append("\", ");
                cases.append("            case ").append(i++).append(": ").append(test).append("(); break;\n");
            }
            write(out, "T" + n, "final class T" + n + " extends " + name + " {\n    private final int n;\n    T" + n + "(int n) { " + (plain ? "" : "super(\"\"); ") + "this.n = n; }\n"
                    + "    static final String[] NAMES = {" + texts + "};\n    @Override protected void runTest() throws Throwable {\n        switch (n) {\n" + cases + "        }\n    }\n}\n");
            write(out, "A" + n, "public class A" + n + " extends android.app.Activity {\n    @Override public void onCreate(android.os.Bundle state) {\n"
                    + "        System.setProperty(\"user.dir\", System.getProperty(\"java.io.tmpdir\"));   // no app may write to /, where it starts\n"
                    + "        for (int i = 0; i < T" + n + ".NAMES.length; i++) Run.one(T" + n + ".NAMES[i], new T" + n + "(i));\n        Run.say(\"done\");\n    }\n}\n");
            list.add(name + " " + tests.size());
        }
        write(out, "Run", "class Run {\n    static void say(String text) { android.util.Log.i(\"test\", text); }\n"
                + "    static void one(String name, junit.framework.TestCase test) {\n        say(\"run \" + name);\n        String what = \"ok\";\n"
                + "        try {\n            test.runBare();\n        } catch (Throwable e) {\n            what = \"FAIL \" + e;\n        }\n        say(\"end \" + name + \" \" + what);\n    }\n}\n");
        Files.write(Paths.get(args[2]), list);
    }

    private static void write(Path folder, String name, String text) throws Exception {
        Files.write(folder.resolve(name + ".java"), ("package hvm;\n\n" + text).getBytes("UTF-8"));
    }
}
