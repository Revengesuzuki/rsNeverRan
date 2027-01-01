// SPDX-License-Identifier: GPL-3.0-or-later
#include "python.h"

#include <gtest/gtest.h>

using namespace rsnr;

namespace {
std::string names(const std::string& text) {
    std::string s;
    const auto all = readPython(text).names;
    for (const auto& n : all) {
        std::string whole = n.name;
        for (int i = n.inside; i >= 0; i = all[static_cast<std::size_t>(i)].inside) whole = all[static_cast<std::size_t>(i)].name + "." + whole;
        s += std::to_string(n.line) + ":" + whole + (n.isClass ? "(" + n.bases + ")" : "") + " ";
    }
    return s;
}
}  // namespace

TEST(Python, FindsFunctionsAndClasses) {
    EXPECT_EQ(names("import x\ndef test_a(): pass\nclass TestB(Base, x.y(1, 2)):\n    @mark\n    async def test_c(self):\n        def test_inner(): pass\n    class TestD:\n        def test_e(self): pass\nif x:\n    def test_f(): pass\nelse:\n\tdef test_g(): pass\n"),
              "2:test_a 3:TestB(Base, x.y(1, 2)) 5:TestB.test_c 7:TestB.TestD() 8:TestB.TestD.test_e 10:test_f 12:test_g ");
    EXPECT_EQ(names("class A[T: (int, str)](B[T], metaclass=M): pass\nclass C: x = 1\n"), "1:A(B[T], metaclass=M) 2:C() ");
}

TEST(Python, IsNotFooledByStringsAndLongLines) {
    EXPECT_EQ(names("'''\ndef test_a(): pass\n'''\nx = \"\"\"a\\\"\"\"\ndef test_b(): pass\n\"\"\"\ny = (1,\ndef_ + 2)\nz = 1 + \\\n  2 # def test_c():\ndef test_d(a='#', b=\"'\"): pass\n"), "11:test_d ");
    EXPECT_EQ(names("x = [\n'(',\n]\ndef test_a(\n  b,\n): pass\r\n\r\ndef test_c(): pass"), "4:test_a 8:test_c ");
}

TEST(Python, ReadsStringsWithFieldsInThem) {
    EXPECT_EQ(names("a = f\"{x[\"'\"]}\"\ndef test_a(): pass\nb = rf'\\{\"'\"}'\ndef test_b(): pass\nc = f'\\N{DASH}{{\"' + '\"'\ndef test_c(): pass\nd = f'{x:{'y'}}{z!r:>{w}}'\ndef test_d(): pass\n"), "2:test_a 4:test_b 6:test_c 8:test_d ");
}

TEST(Python, FieldsInFieldsNeedNoStack) {
    std::string s = "f'";
    for (int i = 0; i < 1'000'000; ++i) s += "{x:";
    EXPECT_EQ(names(s + "\n"), "");
}

TEST(Python, SeveralStatementsShareALine) {
    const auto f = readPython("import a; from b import c as d; x = 1\n"
                              "class A: __test__ = False; pytestmark = m; y = {1: 2}\n"
                              "class B(A): pass; __test__ = True\n"
                              "def test_a(): pass; import no\n"
                              "if x: import e\n"
                              "def test_b(x: int = 1): pass\n"
                              "class C:\n"
                              "    def test_c(self): pass; z = 1\n"
                              "    def test_d(self): pass\n");
    ASSERT_EQ(f.imports.size(), 3u);
    EXPECT_EQ(f.imports[0].name + f.imports[0].module, "a");
    EXPECT_EQ(f.imports[1].as, "d");
    EXPECT_TRUE(f.imports[2].nested);
    ASSERT_EQ(f.names.size(), 7u);
    EXPECT_TRUE(f.names[0].off);
    EXPECT_EQ(f.names[0].marks, std::vector<std::string>{"m"});
    EXPECT_FALSE(f.names[1].off);
    EXPECT_EQ(f.names[5].name + f.names[6].name, "test_ctest_d");
    EXPECT_EQ(f.names[6].inside, 4);
    EXPECT_FALSE(f.names[6].nested);
    EXPECT_EQ(f.names[6].line, 9);
}

TEST(Python, NoSpaceIsNeededAfterTheDots) {
    const auto f = readPython("from .import a\nfrom ..import(b, c)\nfrom .important import d\nfrom . import e\n");
    ASSERT_EQ(f.imports.size(), 5u);
    EXPECT_EQ(f.imports[0].module + f.imports[0].name, ".a");
    EXPECT_EQ(f.imports[2].module + f.imports[2].name, "..c");
    EXPECT_EQ(f.imports[3].module + f.imports[3].name, ".importantd");
    EXPECT_EQ(f.imports[4].module + f.imports[4].name, ".e");
}

TEST(Python, TheLastWordAboutTestCounts) {
    const auto f = readPython("class A:\n    __test__ = False\n    __test__ = True\nclass B: pass\nclass C: pass\nB.__test__ = C.__test__ = False\n__test__: bool = False\n");
    EXPECT_FALSE(f.names[0].off);
    EXPECT_TRUE(f.names[1].off && f.names[2].off && f.off);
}

TEST(Python, ReadsWhatDecidesOverATest) {
    const auto f = readPython("from a.b import (c as d,\n  e)\nfrom . import f\nfrom .g import *\nimport h.i as j, k\npytestmark = [m.slow, m.x(1, 2)]\n@one\n# c\n@two(\n  1)\ndef test_a(): pass\ntry:\n    from l import n\n    class A:\n        pytestmark = m.y\n        __test__ = False\n        def test_b(self): pass\nexcept E: pass\ndef test_c(): __test__ = False\ntest_a.__test__ = False\nclass B: pass\ndel B, C\n");
    std::string s;
    for (const auto& i : f.imports) s += std::to_string(i.line) + ":" + i.module + "/" + i.name + "/" + i.as + (i.nested ? "?" : "") + " ";
    EXPECT_EQ(s, "1:a.b/c/d 1:a.b/e/e 3:./f/f 4:.g/*/* 5:h.i//j 5:k//k 13:l/n/n? ");
    EXPECT_EQ(f.marks, (std::vector<std::string>{"m.slow", "m.x(1, 2)"}));
    EXPECT_FALSE(f.off);
    ASSERT_EQ(f.names.size(), 5u);
    EXPECT_EQ(f.names[0].marks, (std::vector<std::string>{"one", "two(   1)"}));
    EXPECT_TRUE(f.names[0].off);
    EXPECT_FALSE(f.names[0].nested);
    EXPECT_TRUE(f.names[1].nested && f.names[1].off);
    EXPECT_EQ(f.names[1].marks, std::vector<std::string>{"m.y"});
    EXPECT_FALSE(f.names[2].nested);  // it is where its class is
    EXPECT_FALSE(f.names[3].off);
    EXPECT_EQ(f.names[4].deleted, 22);
    EXPECT_TRUE(readPython("__test__ = False\n").off);
}
