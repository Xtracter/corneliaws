/*
 * CorneliaWS JSPZ renderer (trusted local CGI templates).
 * Run with a JDK: java Jspz.java path/to/page.jspz
 * Copyright (c) CrazedoutSoft / Fredrik Roos
 * Distributed under the CorneliaWS license.
 */
import java.io.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.*;
import java.util.regex.*;
import javax.tools.*;

public class Jspz {
    private static final int MAX_TEMPLATE = 1024 * 1024;
    private static final String PAGE = "CorneliaJspzPage";
    private static final Pattern ATTRIBUTE = Pattern.compile(
        "\\s*([A-Za-z][A-Za-z0-9]*)\\s*=\\s*(?:\"([^\"]*)\"|'([^']*)')");

    private record Template(String source, String contentType) {}

    private static String javaString(String s) {
        StringBuilder out = new StringBuilder("\"");
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            switch (c) {
                case '\\' -> out.append("\\\\");
                case '"' -> out.append("\\\"");
                case '\r' -> out.append("\\r");
                case '\n' -> out.append("\\n");
                case '\t' -> out.append("\\t");
                default -> {
                    if (c < 32 || c == 127) out.append(String.format(Locale.ROOT, "\\%03o", (int)c));
                    else out.append(c);
                }
            }
        }
        return out.append('"').toString();
    }

    private static void literal(StringBuilder code, String s) {
        // Keep individual Java string constants well below the class-file limit.
        for (int i = 0; i < s.length();) {
            int end = Math.min(s.length(), i + 4096);
            if (end < s.length() && Character.isHighSurrogate(s.charAt(end - 1))) end--;
            code.append("out.print(").append(javaString(s.substring(i, end))).append(");\n");
            i = end;
        }
    }

    private static Template parse(String text) {
        StringBuilder imports = new StringBuilder("import static java.lang.System.*;\n");
        StringBuilder globals = new StringBuilder();
        StringBuilder code = new StringBuilder();
        String contentType = "text/html; charset=UTF-8";
        boolean contentTypeSet = false;
        int offset = 0;
        while (offset < text.length()) {
            int open = text.indexOf("<%", offset);
            if (open < 0) { literal(code, text.substring(offset)); break; }
            literal(code, text.substring(offset, open));
            if (text.startsWith("<%--", open)) {
                int end = text.indexOf("--%>", open + 4);
                if (end < 0) throw new IllegalArgumentException("Unclosed JSPZ comment");
                offset = end + 4;
                continue;
            }
            int close = text.indexOf("%>", open + 2);
            if (close < 0) throw new IllegalArgumentException("Unclosed JSPZ tag");
            String tag = text.substring(open + 2, close);
            if (tag.startsWith("=")) {
                code.append("out.print(").append(tag.substring(1)).append(");\n");
            } else if (tag.startsWith("!")) {
                globals.append(tag.substring(1)).append('\n');
            } else if (tag.startsWith("@")) {
                String directive = tag.substring(1).strip();
                if (!directive.matches("(?s)page\\s+.*"))
                    throw new IllegalArgumentException("Only JSPZ page directives are supported");
                String attributes = directive.substring(4);
                Matcher m = ATTRIBUTE.matcher(attributes);
                int pos = 0;
                while (m.find()) {
                    if (m.start() != pos && !attributes.substring(pos, m.start()).isBlank())
                        throw new IllegalArgumentException("Malformed JSPZ page directive");
                    String val = m.group(2) != null ? m.group(2) : m.group(3);
                    switch (m.group(1)) {
                        case "import" -> {
                            for (String item : val.split(",", -1)) {
                                item = item.strip();
                                if (!item.matches("(?:static\\s+)?[\\p{javaJavaIdentifierStart}][\\p{javaJavaIdentifierPart}]*(?:\\.[\\p{javaJavaIdentifierStart}][\\p{javaJavaIdentifierPart}]*)+(?:\\.\\*)?"))
                                    throw new IllegalArgumentException("Invalid JSPZ import");
                                imports.append("import ").append(item).append(";\n");
                            }
                        }
                        case "contentType" -> {
                            if (contentTypeSet || val.isBlank() || val.length() > 200 ||
                                val.chars().anyMatch(c -> c < 32 || c > 126))
                                throw new IllegalArgumentException("Invalid JSPZ content type");
                            contentType = val;
                            contentTypeSet = true;
                        }
                        default -> throw new IllegalArgumentException("Unsupported JSPZ page attribute: " + m.group(1));
                    }
                    pos = m.end();
                }
                if (pos == 0 || !attributes.substring(pos).isBlank())
                    throw new IllegalArgumentException("Malformed JSPZ page directive");
            } else {
                code.append(tag).append('\n');
            }
            offset = close + 2;
        }
        String source = imports + "\npublic class " + PAGE + " {\n"
            + "JspzHttpRequest request = new JspzHttpRequest();\n"
            + "private String getEnv(String name) { return java.util.Objects.requireNonNullElse(System.getenv(name), \"\"); }\n"
            + "public " + PAGE + "() throws Exception {\n" + code + "}\n"
            + globals + REQUEST + "\n}\n";
        return new Template(source, contentType);
    }

    // Compatible with the existing C JSPZ engine's request API. Query values
    // are intentionally raw (not URL-decoded), like the original engine.
    private static final String REQUEST = """
        class JspzHttpRequest {
            private byte[] post;
            String getParameter(String name) {
                for (String item : getQueryString().split("&", -1)) {
                    int eq = item.indexOf('=');
                    if (eq >= 0 && item.substring(0, eq).trim().equals(name))
                        return item.substring(eq + 1).trim();
                }
                return null;
            }
            String getContentType() { return getEnv("CONTENT_TYPE"); }
            String getQueryString() { return getEnv("QUERY_STRING"); }
            String getRequestMethod() { return getEnv("REQUEST_METHOD"); }
            int getContentLength() {
                String value = getEnv("CONTENT_LENGTH");
                int length = value.isEmpty() ? 0 : Integer.parseInt(value);
                if (length < 0 || length > 2 * 1024 * 1024)
                    throw new IllegalArgumentException("Invalid content length");
                return length;
            }
            byte[] getPostData() {
                int length = getContentLength();
                if (length == 0) return null;
                if (post == null) {
                    try {
                        post = System.in.readNBytes(length);
                        if (post.length != length) throw new java.io.EOFException("Incomplete CGI body");
                    } catch (java.io.IOException e) {
                        throw new java.io.UncheckedIOException(e);
                    }
                }
                return post.clone();
            }
        }
        """;

    private static List<Path> libraries() throws IOException {
        String work = System.getenv("JSPZ_WORKDIR");
        String home = System.getenv("CORNELIA_HOME");
        Path dir = work != null && !work.isBlank() ? Path.of(work)
                : Path.of(home != null && !home.isBlank() ? home : ".", "JSPZWD");
        if (!Files.isDirectory(dir)) return List.of();
        try (var files = Files.list(dir)) {
            return files.filter(Files::isRegularFile)
                .filter(p -> {
                    String name = p.getFileName().toString().toLowerCase(Locale.ROOT);
                    return name.endsWith(".jar") || name.endsWith(".zip");
                }).map(Path::toAbsolutePath).sorted().toList();
        }
    }

    private static class Source extends SimpleJavaFileObject {
        private final String text;
        Source(String text) { super(URI.create("string:///" + PAGE + ".java"), Kind.SOURCE); this.text = text; }
        @Override public CharSequence getCharContent(boolean ignore) { return text; }
    }

    private static class ByteCode extends SimpleJavaFileObject {
        final ByteArrayOutputStream data = new ByteArrayOutputStream();
        ByteCode(String name, Kind kind) {
            super(URI.create("mem:///" + name.replace('.', '/') + kind.extension), kind);
        }
        @Override public OutputStream openOutputStream() { return data; }
    }

    private static void render(Template template) throws Exception {
        JavaCompiler compiler = ToolProvider.getSystemJavaCompiler();
        if (compiler == null) throw new IllegalStateException("JSPZ requires a JDK, not a runtime-only Java installation");
        List<Path> libs = libraries();
        Map<String, ByteCode> classes = new HashMap<>();
        DiagnosticCollector<JavaFileObject> diagnostics = new DiagnosticCollector<>();
        try (StandardJavaFileManager standard = compiler.getStandardFileManager(diagnostics, Locale.ROOT, StandardCharsets.UTF_8);
             var manager = new ForwardingJavaFileManager<StandardJavaFileManager>(standard) {
                 @Override public JavaFileObject getJavaFileForOutput(Location location, String name,
                         JavaFileObject.Kind kind, FileObject sibling) {
                     ByteCode result = new ByteCode(name, kind);
                     classes.put(name, result);
                     return result;
                 }
             }) {
            // Explicitly disable annotation processors and keep class output in memory.
            standard.setLocationFromPaths(StandardLocation.CLASS_PATH, libs);
            Boolean ok = compiler.getTask(null, manager, diagnostics,
                    List.of("-proc:none"), null, List.of(new Source(template.source()))).call();
            if (!Boolean.TRUE.equals(ok)) {
                for (var d : diagnostics.getDiagnostics())
                    System.err.println("JSPZ compile: " + d.getKind() + " line " + d.getLineNumber() + ": " + d.getMessage(Locale.ROOT));
                throw new IllegalArgumentException("JSPZ compilation failed");
            }
        }
        URL[] urls = new URL[libs.size()];
        for (int i = 0; i < urls.length; i++) urls[i] = libs.get(i).toUri().toURL();
        try (URLClassLoader loader = new URLClassLoader(urls, Jspz.class.getClassLoader()) {
            @Override protected Class<?> findClass(String name) throws ClassNotFoundException {
                ByteCode code = classes.get(name);
                if (code == null) return super.findClass(name);
                byte[] bytes = code.data.toByteArray();
                return defineClass(name, bytes, 0, bytes.length);
            }
        }) {
            // No CGI success header until compilation is successful.
            System.out.print("Content-Type: " + template.contentType() + "\r\n\r\n");
            Class.forName(PAGE, true, loader).getConstructor().newInstance();
            System.out.flush();
            if (System.out.checkError()) throw new IOException("CGI output failed");
        }
    }

    public static void main(String[] args) {
        try {
            if (args.length != 1) throw new IllegalArgumentException("Usage: java Jspz.java PAGE.jspz");
            Path page = Path.of(args[0]);
            String name = page.getFileName().toString().toLowerCase(Locale.ROOT);
            if (!name.endsWith(".jspz") && !name.endsWith(".jsp"))
                throw new IllegalArgumentException("Expected a .jspz or .jsp file");
            byte[] bytes;
            try (InputStream in = Files.newInputStream(page)) {
                bytes = in.readNBytes(MAX_TEMPLATE + 1);
            }
            if (bytes.length > MAX_TEMPLATE) throw new IllegalArgumentException("JSPZ template exceeds 1 MiB");
            String text = StandardCharsets.UTF_8.newDecoder().decode(java.nio.ByteBuffer.wrap(bytes)).toString();
            if (text.startsWith("\uFEFF")) text = text.substring(1);
            System.setOut(new PrintStream(new FileOutputStream(FileDescriptor.out), true, StandardCharsets.UTF_8));
            render(parse(text));
        } catch (Exception e) {
            System.err.println("JSPZ: " + e);
            System.exit(1);
        }
    }
}
