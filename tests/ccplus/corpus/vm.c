/* vm.c — a small stack-based bytecode interpreter. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum OpCode {
    OP_PUSH = 1,
    OP_ADD,
    OP_SUB,
    OP_MUL,
    OP_DIV,
    OP_DUP,
    OP_DROP,
    OP_SWAP,
    OP_PRINT,
    OP_JMP,
    OP_JMP_IF_ZERO,
    OP_HALT
};

typedef struct Instruction {
    int opcode;
    int operand;
} Instruction;

typedef struct Program {
    Instruction *code;
    int length;
    int capacity;
} Program;

typedef struct Machine {
    int stack[64];
    int sp;
    int pc;
    int steps;
    int halted;
} Machine;

static void program_init(Program *program) {
    program->code = NULL;
    program->length = 0;
    program->capacity = 0;
}

static void program_emit(Program *program, int opcode, int operand) {
    if (program->length == program->capacity) {
        int next = program->capacity == 0 ? 16 : program->capacity * 2;
        Instruction *grown = (Instruction *)realloc(program->code, (size_t)next * sizeof(Instruction));
        if (grown == NULL)
            return;
        program->code = grown;
        program->capacity = next;
    }
    program->code[program->length].opcode = opcode;
    program->code[program->length].operand = operand;
    program->length++;
}

static void program_free(Program *program) {
    free(program->code);
    program->code = NULL;
    program->length = 0;
    program->capacity = 0;
}

static int run(Machine *machine, const Program *program) {
    int error = 0;
    while (!machine->halted && machine->pc >= 0 && machine->pc < program->length && !error) {
        Instruction ins = program->code[machine->pc];
        machine->pc++;
        machine->steps++;
        switch (ins.opcode) {
        case OP_PUSH:
            if (machine->sp >= 64) {
                printf("stack overflow at pc=%d\n", machine->pc - 1);
                error = 1;
                break;
            }
            machine->stack[machine->sp++] = ins.operand;
            break;
        case OP_ADD:
        case OP_SUB:
        case OP_MUL:
        case OP_DIV: {
            int a;
            int b;
            if (machine->sp < 2) {
                printf("stack underflow at pc=%d\n", machine->pc - 1);
                error = 1;
                break;
            }
            b = machine->stack[--machine->sp];
            a = machine->stack[--machine->sp];
            if (ins.opcode == OP_ADD)
                machine->stack[machine->sp++] = a + b;
            else if (ins.opcode == OP_SUB)
                machine->stack[machine->sp++] = a - b;
            else if (ins.opcode == OP_MUL)
                machine->stack[machine->sp++] = a * b;
            else if (b == 0) {
                printf("division by zero at pc=%d\n", machine->pc - 1);
                error = 1;
            } else
                machine->stack[machine->sp++] = a / b;
            break;
        }
        case OP_DUP:
            if (machine->sp < 1)
                error = 1;
            else
                machine->stack[machine->sp] = machine->stack[machine->sp - 1], machine->sp++;
            break;
        case OP_DROP:
            if (machine->sp < 1)
                error = 1;
            else
                machine->sp--;
            break;
        case OP_SWAP:
            if (machine->sp < 2)
                error = 1;
            else {
                int t = machine->stack[machine->sp - 1];
                machine->stack[machine->sp - 1] = machine->stack[machine->sp - 2];
                machine->stack[machine->sp - 2] = t;
            }
            break;
        case OP_PRINT:
            if (machine->sp < 1)
                error = 1;
            else
                printf("%d\n", machine->stack[machine->sp - 1]);
            break;
        case OP_JMP:
            machine->pc = ins.operand;
            break;
        case OP_JMP_IF_ZERO:
            if (machine->sp < 1)
                error = 1;
            else if (machine->stack[--machine->sp] == 0)
                machine->pc = ins.operand;
            break;
        case OP_HALT:
            machine->halted = 1;
            break;
        default:
            printf("illegal opcode %d\n", ins.opcode);
            error = 1;
            break;
        }
    }
    if (!error && !machine->halted) {
        printf("program ended without HALT\n");
        error = 1;
    }
    return error == 0 && machine->sp == 0;
}

/* countdown: push n; loop: print; dup; push 1; sub; dup; jmp_if_zero end; jmp loop; end: drop; halt */
static void build_countdown(Program *program, int start) {
    program_emit(program, OP_PUSH, start);
    /* loop at 1 */
    program_emit(program, OP_PRINT, 0);
    program_emit(program, OP_PUSH, 1);
    program_emit(program, OP_SUB, 0);
    program_emit(program, OP_DUP, 0);
    program_emit(program, OP_JMP_IF_ZERO, 8);
    program_emit(program, OP_JMP, 1);
    program_emit(program, OP_DROP, 0);
    program_emit(program, OP_HALT, 0);
}

static int factorial(int n) {
    return n <= 1 ? 1 : n * factorial(n - 1);
}

int main(void) {
    Program program;
    Machine machine;
    int ok;
    program_init(&program);
    program_emit(&program, OP_PUSH, 6);
    program_emit(&program, OP_PUSH, 7);
    program_emit(&program, OP_MUL, 0);
    program_emit(&program, OP_DUP, 0);
    program_emit(&program, OP_PRINT, 0);
    program_emit(&program, OP_SWAP, 0);
    program_emit(&program, OP_DROP, 0);
    program_emit(&program, OP_HALT, 0);
    memset(&machine, 0, sizeof(machine));
    ok = run(&machine, &program);
    printf("stack-arithmetic ok=%d steps=%d sp=%d\n", ok, machine.steps, machine.sp);
    program_free(&program);

    program_init(&program);
    build_countdown(&program, 5);
    memset(&machine, 0, sizeof(machine));
    printf("countdown:\n");
    ok = run(&machine, &program);
    printf("countdown ok=%d steps=%d\n", ok, machine.steps);
    program_free(&program);

    printf("factorial(6)=%d\n", factorial(6));
    return 0;
}
