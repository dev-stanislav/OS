/* Exercise the JavaScript runtime with the MiniOS allocator and libc. */
#include <quickjs.h>
#include <stdio.h>
#include <string.h>

static int ticks;
static int interrupted(JSRuntime *rt, void *opaque)
{
    (void)rt;
    (void)opaque;
    return ++ticks > 20;
}

static int check(JSContext *ctx, const char *code, const char *expected)
{
    JSValue value = JS_Eval(ctx, code, strlen(code), "test.js", JS_EVAL_TYPE_GLOBAL);
    int threw = JS_IsException(value);
    if (threw) value = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, value);
    int ok = !threw && s && !strcmp(s, expected);
    if (!ok) printf("js: expected %s, got %s\n", expected, s ? s : "<none>");
    JS_FreeCString(ctx, s);
    JS_FreeValue(ctx, value);
    return ok;
}

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return 1;
    JS_SetMaxStackSize(rt, 160 << 10);
    JS_SetMemoryLimit(rt, 12 << 20);
    JSContext *ctx = JS_NewContext(rt);
    if (!ctx) return 2;
    int ok = check(ctx, "[1,2,3,4].map(x => x*x).reduce((a,b) => a+b)", "30");
    ok &= check(ctx, "JSON.parse('{\"ok\":true}')?.ok && /вітаю/iu.test('Вітаю')", "true");
    ok &= check(ctx, "new Date(0).toISOString()", "1970-01-01T00:00:00.000Z");
    ok &= check(ctx, "let a = 0; Promise.resolve(41).then(x => a = x+1); a", "0");
    JSContext *which = NULL;
    ok &= JS_ExecutePendingJob(rt, &which) == 1 && check(ctx, "a", "42");
    ok &= check(ctx, "typeof os + ':' + typeof std + ':' + typeof require", "undefined:undefined:undefined");
    JS_SetInterruptHandler(rt, interrupted, NULL);
    const char *loop = "while(true){}";
    JSValue result = JS_Eval(ctx, loop, strlen(loop), "loop.js", JS_EVAL_TYPE_GLOBAL);
    ok &= ticks > 20 && JS_IsException(result);
    if (JS_IsException(result)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, result);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    if (ok) puts("quickjs: ok");
    return !ok;
}
