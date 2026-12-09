#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_kernel_program(void) {
    const char *src =
        "import std.core.mem\n"
        "\n"
        "const VGA_ADDR: usize = 0xB8000\n"
        "\n"
        "enum IrqMode {\n"
        "    Disabled = 0,\n"
        "    Enabled = 1\n"
        "}\n"
        "\n"
        "@packed\n"
        "struct GdtEntry {\n"
        "    limit_low: u16\n"
        "    base_low: u16\n"
        "    access: u8\n"
        "    fn size() -> usize {\n"
        "        return sizeof(GdtEntry)\n"
        "    }\n"
        "}\n"
        "\n"
        "@align(16)\n"
        "@section(\".data.gdt\")\n"
        "mut gdt: [3]GdtEntry\n"
        "\n"
        "extern \"C\" fn outb(port: u16, val: u8)\n"
        "\n"
        "@inline\n"
        "fn vga_write(idx: usize, ch: u16) {\n"
        "    let vga = VGA_ADDR as *volatile u16\n"
        "    let p = (vga as usize + idx * 2) as *volatile u16\n"
        "    *p = ch\n"
        "}\n"
        "\n"
        "@export\n"
        "fn kernel_main(buf: []u8) -> i64 {\n"
        "    defer outb(0x80, 0)\n"
        "    gdt[0] = GdtEntry {\n"
        "        limit_low: 0xFFFF,\n"
        "        base_low: 0,\n"
        "        access: 0x9A\n"
        "    }\n"
        "    let mut sum: i64 = 0\n"
        "    for i in 0..10 {\n"
        "        if i == 3 {\n"
        "            continue\n"
        "        } elif i == 8 {\n"
        "            break\n"
        "        } else {\n"
        "            sum += i\n"
        "        }\n"
        "    }\n"
        "    let mut n = 5\n"
        "    while n > 0 and not false {\n"
        "        n -= 1\n"
        "    }\n"
        "    let arr = [1, 2, 3]\n"
        "    let al = alignof(GdtEntry)\n"
        "    vga_write(0, 0x0F41)\n"
        "    asm(\"outb %0, %1\", 0x20, 0x11)\n"
        "    asm {\n"
        "        \"cli\"\n"
        "        \"hlt\"\n"
        "    }\n"
        "    return sum + arr[0] + (al as i64)\n"
        "}\n";

    Lexer lex;
    lexer_init(&lex, src, strlen(src));

    Parser parser;
    parser_init(&parser, &lex);
    Program prog = parser_parse_program(&parser);

    assert(!parser.had_error);
    assert(prog.count == 8);

    /* 0: import std.core.mem */
    Decl *d_imp = prog.decls[0];
    assert(d_imp->kind == DECL_IMPORT);
    assert(d_imp->as.import_decl.part_count == 3);
    assert(strcmp(d_imp->as.import_decl.parts[0], "std") == 0);
    assert(strcmp(d_imp->as.import_decl.parts[1], "core") == 0);
    assert(strcmp(d_imp->as.import_decl.parts[2], "mem") == 0);

    /* 1: const VGA_ADDR: usize = 0xB8000 */
    Decl *d_const = prog.decls[1];
    assert(d_const->kind == DECL_CONST);
    assert(strcmp(d_const->as.const_decl.name, "VGA_ADDR") == 0);
    assert(d_const->as.const_decl.type->kind == TYPE_USIZE);
    assert(d_const->as.const_decl.value->kind == EXPR_INT);
    assert(d_const->as.const_decl.value->as.int_val == 0xB8000);

    /* 2: enum IrqMode */
    Decl *d_enum = prog.decls[2];
    assert(d_enum->kind == DECL_ENUM);
    assert(strcmp(d_enum->as.enum_decl.name, "IrqMode") == 0);
    assert(d_enum->as.enum_decl.variant_count == 2);
    assert(strcmp(d_enum->as.enum_decl.variants[0].name, "Disabled") == 0);
    assert(d_enum->as.enum_decl.variants[0].value->as.int_val == 0);

    /* 3: @packed struct GdtEntry */
    Decl *d_struct = prog.decls[3];
    assert(d_struct->kind == DECL_STRUCT);
    assert(d_struct->attrs.flags & ATTR_PACKED);
    assert(strcmp(d_struct->as.struct_decl.name, "GdtEntry") == 0);
    assert(d_struct->as.struct_decl.field_count == 3);
    assert(d_struct->as.struct_decl.method_count == 1);
    assert(strcmp(d_struct->as.struct_decl.methods[0]->as.fn.name, "size") == 0);

    /* 4: @align(16) @section(".data.gdt") mut gdt: [3]GdtEntry */
    Decl *d_global = prog.decls[4];
    assert(d_global->kind == DECL_GLOBAL);
    assert(d_global->attrs.align == 16);
    assert(d_global->attrs.section_name != NULL);
    assert(strcmp(d_global->attrs.section_name, ".data.gdt") == 0);
    assert(d_global->as.global_decl.is_mut == true);
    assert(d_global->as.global_decl.type->kind == TYPE_ARRAY);
    assert(d_global->as.global_decl.type->as.array.size->as.int_val == 3);
    assert(d_global->as.global_decl.type->as.array.elem->kind == TYPE_NAMED);

    /* 5: extern "C" fn outb */
    Decl *d_ext = prog.decls[5];
    assert(d_ext->kind == DECL_FN);
    assert(d_ext->as.fn.is_extern == true);
    assert(strcmp(d_ext->as.fn.extern_abi, "C") == 0);
    assert(d_ext->as.fn.body == NULL);
    assert(d_ext->as.fn.param_count == 2);

    /* 6: @inline fn vga_write */
    Decl *d_vga = prog.decls[6];
    assert(d_vga->kind == DECL_FN);
    assert(d_vga->attrs.flags & ATTR_INLINE);
    Stmt *vga_body = d_vga->as.fn.body;
    assert(vga_body->kind == STMT_BLOCK);
    assert(vga_body->as.block.count == 3);
    Stmt *let_vga = vga_body->as.block.stmts[0];
    assert(let_vga->kind == STMT_LET);
    assert(let_vga->as.let.init->kind == EXPR_CAST);
    assert(let_vga->as.let.init->as.cast.target_type->kind == TYPE_PTR);
    assert(let_vga->as.let.init->as.cast.target_type->as.ptr.is_volatile == true);
    assert(let_vga->as.let.init->as.cast.target_type->as.ptr.elem->kind == TYPE_U16);
    Stmt *deref_assign = vga_body->as.block.stmts[2];
    assert(deref_assign->kind == STMT_ASSIGN);
    assert(deref_assign->as.assign.op == ASSIGN_EQ);
    assert(deref_assign->as.assign.target->kind == EXPR_UNARY);
    assert(deref_assign->as.assign.target->as.unary.op == UN_DEREF);

    /* 7: @export fn kernel_main(buf: []u8) -> i64 */
    Decl *d_main = prog.decls[7];
    assert(d_main->kind == DECL_FN);
    assert(d_main->attrs.flags & ATTR_EXPORT);
    assert(d_main->as.fn.param_count == 1);
    assert(d_main->as.fn.params[0].type->kind == TYPE_SLICE);
    assert(d_main->as.fn.params[0].type->as.slice.elem->kind == TYPE_U8);
    assert(d_main->as.fn.return_type->kind == TYPE_I64);

    Stmt *body = d_main->as.fn.body;
    assert(body->kind == STMT_BLOCK);
    assert(body->as.block.count == 12);

    /* defer outb(0x80, 0) */
    assert(body->as.block.stmts[0]->kind == STMT_DEFER);
    assert(body->as.block.stmts[0]->as.defer_stmt.stmt->kind == STMT_EXPR);

    /* gdt[0] = GdtEntry { ... } */
    Stmt *s_gdt = body->as.block.stmts[1];
    assert(s_gdt->kind == STMT_ASSIGN);
    assert(s_gdt->as.assign.target->kind == EXPR_INDEX);
    assert(s_gdt->as.assign.value->kind == EXPR_STRUCT_LIT);
    assert(s_gdt->as.assign.value->as.struct_lit.field_count == 3);

    /* for i in 0..10 { if ... elif ... else ... } */
    Stmt *s_for = body->as.block.stmts[3];
    assert(s_for->kind == STMT_FOR_RANGE);
    assert(strcmp(s_for->as.for_range.var_name, "i") == 0);
    assert(s_for->as.for_range.inclusive == false);
    Stmt *s_if = s_for->as.for_range.body->as.block.stmts[0];
    assert(s_if->kind == STMT_IF);
    assert(s_if->as.if_stmt.elif_count == 1);
    assert(s_if->as.if_stmt.else_block != NULL);

    /* while n > 0 and not false */
    Stmt *s_while = body->as.block.stmts[5];
    assert(s_while->kind == STMT_WHILE);
    assert(s_while->as.while_stmt.cond->kind == EXPR_BINARY);
    assert(s_while->as.while_stmt.cond->as.binary.op == BIN_AND);

    /* asm("outb %0, %1", 0x20, 0x11) */
    Stmt *s_asm1 = body->as.block.stmts[9];
    assert(s_asm1->kind == STMT_ASM);
    assert(s_asm1->as.asm_stmt.line_count == 1);
    assert(s_asm1->as.asm_stmt.arg_count == 2);

    /* asm { "cli" "hlt" } */
    Stmt *s_asm2 = body->as.block.stmts[10];
    assert(s_asm2->kind == STMT_ASM);
    assert(s_asm2->as.asm_stmt.line_count == 2);
    assert(strcmp(s_asm2->as.asm_stmt.lines[0], "cli") == 0);
    assert(strcmp(s_asm2->as.asm_stmt.lines[1], "hlt") == 0);

    Stmt *s_ret = body->as.block.stmts[11];
    assert(s_ret->kind == STMT_RETURN);

    ast_dump(&prog);
    ast_free_program(&prog);
    printf("test_kernel_program: BASARILI\n");
}

static void test_syntax_error(void) {
    const char *bad_src = "fn bozuk(a: ) { let = 5 }\n";
    Lexer lex;
    lexer_init(&lex, bad_src, strlen(bad_src));
    Parser parser;
    parser_init(&parser, &lex);
    Program prog = parser_parse_program(&parser);
    assert(parser.had_error == true);
    ast_free_program(&prog);
    printf("test_syntax_error: BASARILI\n");
}

int main(void) {
    test_kernel_program();
    test_syntax_error();
    printf("Tum parser testleri basariyla gecti!\n");
    return 0;
}
