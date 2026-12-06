#include "test.h"

#include "json.h"
#include "util.h"

static void test_parse(void)
{
    char err[128];
    jval *root;
    const char *text = "{\"a\": 1, \"b\": [true, null, \"x\"], \"a\": 2,"
                       " \"c\": {\"n\": -3.5e2}, \"s\": \"a\\u0042\\n\"}";
    jval *a;
    jval *b;
    jval *c;
    jval *s;

    root = json_parse(text, strlen(text), err, sizeof err);
    T_CHECK(root != NULL);
    if (!root)
        return;
    a = json_get(root, "a");
    T_CHECK(a && a->type == JSON_NUMBER && a->number == 2);
    b = json_get(root, "b");
    T_CHECK(b && b->type == JSON_ARRAY && b->count == 3);
    T_CHECK(b->items[0]->type == JSON_BOOL && b->items[0]->boolean == 1);
    T_CHECK(b->items[1]->type == JSON_NULL);
    T_CHECK(b->items[2]->type == JSON_STRING &&
            str_eq(b->items[2]->string, "x"));
    c = json_get(root, "c");
    T_CHECK(c && c->type == JSON_OBJECT);
    T_CHECK(json_get(c, "n") && json_get(c, "n")->number == -350);
    s = json_get(root, "s");
    T_CHECK(s && str_eq(s->string, "aB\n"));
    json_free(root);

    T_CHECK(json_parse("{\"a\":}", 6, err, sizeof err) == NULL);
    T_CHECK(json_parse("[1,2", 4, err, sizeof err) == NULL);
    T_CHECK(json_parse("", 0, err, sizeof err) == NULL);
    T_CHECK(json_parse("{} trailing", 11, err, sizeof err) == NULL);
}

static void test_write(void)
{
    sbuf out;
    jw w;
    char *text;

    sbuf_init(&out);
    jw_init(&w, &out);
    jw_begin_object(&w);
    jw_key(&w, "a");
    jw_string(&w, "x<y & z\n");
    jw_key(&w, "b");
    jw_begin_array(&w);
    jw_elem(&w);
    jw_int(&w, 1);
    jw_elem(&w);
    jw_begin_object(&w);
    jw_end_object(&w);
    jw_end_array(&w);
    jw_key(&w, "c");
    jw_number(&w, 0.04);
    jw_key(&w, "d");
    jw_bool(&w, 1);
    jw_key(&w, "e");
    jw_null(&w);
    jw_end_object(&w);

    text = out.data;
    T_STREQ(text,
            "{\n"
            "  \"a\": \"x\\u003cy \\u0026 z\\n\",\n"
            "  \"b\": [\n"
            "    1,\n"
            "    {}\n"
            "  ],\n"
            "  \"c\": 0.04,\n"
            "  \"d\": true,\n"
            "  \"e\": null\n"
            "}");
    sbuf_free(&out);

    sbuf_init(&out);
    jw_init(&w, &out);
    jw_begin_array(&w);
    jw_end_array(&w);
    T_STREQ(out.data, "[]");
    sbuf_free(&out);
}

void test_json_run(void)
{
    test_parse();
    test_write();
}
