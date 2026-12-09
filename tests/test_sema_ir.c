#include "lexer.h"
#include "ast.h"
#include "parser.h"
#include "sema.h"
#include "ir.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static Program parse_src(const char *src) {
    Lexer lex;
    lexer_init(&lex, src, strlen(src));
    Parser parser;
    parser_init(&parser, &lex);
    Program prog = parser_parse_program(&parser);
    assert(!parser.had_error);
    return prog;
}

static void test_let_immutable_error(void) {
    const char *src =
        "fn foo() -> i64 {\n"
        "    let x: i64 = 10\n"
        "    x = 20\n"
        "    return x\n"
        "}\n";

    Program prog = parse_src(src);
    SemaContext sema;
    sema_init(&sema);
    bool ok = sema_analyze(&prog, &sema);
    assert(!ok);
    assert(sema.error_count >= 1);

    sema_free(&sema);
    ast_free_program(&prog);
    printf("PASS: test_let_immutable_error\n");
}

static void test_break_outside_loop_error(void) {
    const char *src =
        "fn bar() {\n"
        "    break\n"
        "}\n";

    Program prog = parse_src(src);
    SemaContext sema;
    sema_init(&sema);
    bool ok = sema_analyze(&prog, &sema);
    assert(!ok);
    assert(sema.error_count >= 1);

    sema_free(&sema);
    ast_free_program(&prog);
    printf("PASS: test_break_outside_loop_error\n");
}

static void test_kernel_sema_and_ir(void) {
    const char *src =
        "const VGA_ADDR: usize = 0xB8000\n"
        "\n"
        "@packed\n"
        "struct GdtEntry {\n"
        "    limit_low: u16\n"
        "    base_low: u16\n"
        "    base_mid: u8\n"
        "    access: u8\n"
        "    granularity: u8\n"
        "    base_high: u8\n"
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
        "    let p = (VGA_ADDR + idx * 2) as *volatile u16\n"
        "    *p = ch\n"
        "}\n"
        "\n"
        "@export\n"
        "fn kernel_main() -> i64 {\n"
        "    defer outb(0x80, 1)\n"
        "    defer outb(0x80, 2)\n"
        "    let sz = sizeof(GdtEntry)\n"
        "    let mut sum: i64 = 0\n"
        "    for i in 0..5 {\n"
        "        if i == 2 {\n"
        "            sum += 10\n"
        "        } else {\n"
        "            sum += i\n"
        "        }\n"
        "    }\n"
        "    vga_write(0, 0x0F41)\n"
        "    asm(\"cli\")\n"
        "    return sum + (sz as i64)\n"
        "}\n";

    Program prog = parse_src(src);
    SemaContext sema;
    sema_init(&sema);
    bool ok = sema_analyze(&prog, &sema);
    assert(ok);

    /* GdtEntry @packed boyutu tam 8 bayt olmali */
    SemaStruct *gdt_st = sema_find_struct(&sema, "GdtEntry");
    assert(gdt_st != NULL);
    assert(gdt_st->is_packed);
    assert(gdt_st->size == 8);
    assert(gdt_st->align == 1);
    assert(gdt_st->fields[0].offset == 0);
    assert(gdt_st->fields[1].offset == 2);
    assert(gdt_st->fields[2].offset == 4);
    assert(gdt_st->fields[3].offset == 5);
    assert(gdt_st->fields[4].offset == 6);
    assert(gdt_st->fields[5].offset == 7);

    /* IR uretimi */
    IRModule *mod = ir_build(&prog, &sema);
    assert(mod != NULL);
    assert(mod->global_count == 2);
    assert(mod->func_count == 3); /* outb, vga_write, kernel_main */

    /* vga_write icinde volatile store olmali */
    IRFunc *f_vga = &mod->funcs[1];
    assert(strcmp(f_vga->name, "vga_write") == 0);
    assert(f_vga->is_inline);
    bool found_volatile_store = false;
    for (size_t i = 0; i < f_vga->instr_count; i++) {
        if (f_vga->instrs[i].op == IR_STORE && f_vga->instrs[i].is_volatile) {
            found_volatile_store = true;
            break;
        }
    }
    assert(found_volatile_store);

    /* kernel_main icinde defer ters sirada (once 2 sonra 1) ve return oncesinde yayilmali */
    IRFunc *f_main = &mod->funcs[2];
    assert(strcmp(f_main->name, "kernel_main") == 0);
    assert(f_main->is_export);
    int outb_vals[4];
    int outb_cnt = 0;
    bool found_asm = false;
    bool found_ret = false;
    for (size_t i = 0; i < f_main->instr_count; i++) {
        IRInstr *in = &f_main->instrs[i];
        if (in->op == IR_CALL && in->call_name && strcmp(in->call_name, "outb") == 0) {
            if (outb_cnt < 4 && in->arg_count == 2 && in->args[1].kind == OP_IMM_INT) {
                outb_vals[outb_cnt++] = (int)in->args[1].as.imm_int;
            }
        }
        if (in->op == IR_ASM) found_asm = true;
        if (in->op == IR_RET) found_ret = true;
    }
    assert(found_asm);
    assert(found_ret);
    assert(outb_cnt >= 2);
    assert(outb_vals[0] == 2);
    assert(outb_vals[1] == 1);

    printf("\n--- IR DUMP ---\n");
    ir_dump(mod, stdout);
    printf("--- END IR DUMP ---\n");

    ir_free(mod);
    sema_free(&sema);
    ast_free_program(&prog);
    printf("PASS: test_kernel_sema_and_ir\n");
}

int main(void) {
    test_let_immutable_error();
    test_break_outside_loop_error();
    test_kernel_sema_and_ir();
    printf("Tum Sema & IR testleri basarili!\n");
    return 0;
}
