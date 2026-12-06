#include "test.h"

#include "profile.h"
#include "util.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *sample_json =
    "{\n"
    "  \"name\": \"测试学校\",\n"
    "  \"school_code\": \"SC1\",\n"
    "  \"auth_mode\": \"PEAP\",\n"
    "  \"service_name\": \"校园网\",\n"
    "  \"static_id\": \"id-1\",\n"
    "  \"self_service_url\": \"https://self.example/\",\n"
    "  \"update_url\": \"https://upd.example/\",\n"
    "  \"portal_url\": \"https://portal.example/\",\n"
    "  \"sam_host\": \"sam.example\",\n"
    "  \"sam_port\": 1812,\n"
    "  \"dhcp_mode\": \"before\",\n"
    "  \"dhcp_timeout\": 30,\n"
    "  \"dhcp_option82\": true,\n"
    "  \"ad_domain\": \"ad.example\",\n"
    "  \"ad_timeout\": 120.5,\n"
    "  \"engine_version\": \"6.56\",\n"
    "  \"notes\": \"note\",\n"
    "  \"unknown_field\": {\"x\": 1}\n"
    "}\n";

static void test_parse(void)
{
    profile p;
    char err[256];

    T_INT(profile_parse(sample_json, strlen(sample_json), "fallback", &p, err,
                        sizeof err),
          0);
    T_STREQ(p.name, "测试学校");
    T_STREQ(p.school_code, "SC1");
    T_STREQ(p.auth_mode, "PEAP");
    T_STREQ(p.service_name, "校园网");
    T_STREQ(p.sam_host, "sam.example");
    T_INT(p.sam_port, 1812);
    T_STREQ(p.dhcp_mode, "before");
    T_CHECK(p.dhcp_timeout == 30);
    T_INT(p.dhcp_option82, 1);
    T_CHECK(p.ad_timeout > 120.4 && p.ad_timeout < 120.6);
    T_STREQ(p.notes, "note");
    profile_free(&p);

    /* Missing name falls back to the file stem. */
    T_INT(profile_parse("{\"auth_mode\":\"EAPMD5\"}", 22, "stem", &p, err,
                        sizeof err),
          0);
    T_STREQ(p.name, "stem");
    T_STREQ(p.auth_mode, "EAPMD5");
    profile_free(&p);

    T_CHECK(profile_parse("{broken", 7, "x", &p, err, sizeof err) != 0);
    T_CHECK(str_contains(err, "档案 JSON 解析失败"));
    T_CHECK(profile_parse("{\"name\": 5}", 11, "x", &p, err, sizeof err) != 0);
    T_CHECK(str_contains(err, "cannot unmarshal"));
}

static void test_write_json(void)
{
    profile p;
    sbuf out;

    profile_init(&p);
    free(p.name);
    p.name = xstrdup("N");
    free(p.auth_mode);
    p.auth_mode = xstrdup("PEAP");
    p.sam_port = 1812;
    p.dhcp_timeout = 30;
    p.ad_timeout = 120.5;
    p.dhcp_option82 = 1;
    sbuf_init(&out);
    profile_write_json(&p, &out);
    T_STREQ(out.data,
            "{\n"
            "  \"name\": \"N\",\n"
            "  \"school_code\": \"\",\n"
            "  \"auth_mode\": \"PEAP\",\n"
            "  \"service_name\": \"\",\n"
            "  \"static_id\": \"\",\n"
            "  \"self_service_url\": \"\",\n"
            "  \"update_url\": \"\",\n"
            "  \"portal_url\": \"\",\n"
            "  \"sam_host\": \"\",\n"
            "  \"sam_port\": 1812,\n"
            "  \"dhcp_mode\": \"\",\n"
            "  \"dhcp_timeout\": 30,\n"
            "  \"dhcp_option82\": true,\n"
            "  \"ad_domain\": \"\",\n"
            "  \"ad_timeout\": 120.5,\n"
            "  \"engine_version\": \"\",\n"
            "  \"notes\": \"\"\n"
            "}");
    sbuf_free(&out);
    profile_free(&p);
}

static void test_list(void)
{
    char directory[] = "/tmp/rjprofXXXXXX";
    char *files;
    int count = 0;
    char **listed;
    FILE *file;

    T_CHECK(mkdtemp(directory) != NULL);
    files = xmalloc(strlen(directory) + 16);
    sprintf(files, "%s/b.json", directory);
    file = fopen(files, "wb");
    fputs("{\"name\":\"B\"}", file);
    fclose(file);
    sprintf(files, "%s/a.json", directory);
    file = fopen(files, "wb");
    fputs("{\"name\":\"A\"}", file);
    fclose(file);
    sprintf(files, "%s/c.txt", directory);
    file = fopen(files, "wb");
    fputs("x", file);
    fclose(file);

    listed = profile_list(directory, &count);
    T_INT(count, 2);
    T_CHECK(str_has_suffix_ci(listed[0], "a.json"));
    T_CHECK(str_has_suffix_ci(listed[1], "b.json"));
    profile_list_free(listed, count);

    unlink(files);
    sprintf(files, "%s/a.json", directory);
    unlink(files);
    sprintf(files, "%s/b.json", directory);
    unlink(files);
    rmdir(directory);
    free(files);
}

static char *read_text(const char *path)
{
    uint8_t *data;
    size_t len;
    char *text;

    if (read_file(path, &data, &len) != 0)
        return NULL;
    text = xmalloc(len + 1);
    memcpy(text, data, len);
    text[len] = '\0';
    free(data);
    return text;
}

static void test_import(void)
{
    char directory[] = "/tmp/rjimpXXXXXX";
    char *config_path;
    char *profile_path;
    char *text;
    profile p;
    profile_import_result result;
    char err[256];
    FILE *file;

    T_CHECK(mkdtemp(directory) != NULL);
    config_path = xmalloc(strlen(directory) + 32);
    profile_path = xmalloc(strlen(directory) + 32);
    sprintf(config_path, "%s/ruijie-auth", directory);
    sprintf(profile_path, "%s/school.json", directory);
    file = fopen(profile_path, "wb");
    fputs(sample_json, file);
    fclose(file);
    file = fopen(config_path, "wb");
    fputs("# keep this comment\n"
          "config auth 'main'\n"
          "\toption enabled '1'\n"
          "\toption retries '7'\n"
          "\n"
          "config account 'one'\n"
          "\toption username 'u'\n"
          "\toption password 'p'\n",
          file);
    fclose(file);

    T_INT(profile_load(profile_path, &p, err, sizeof err), 0);
    T_INT(profile_import(&p, config_path, profile_path, &result, err,
                         sizeof err),
          0);
    T_STREQ(result.profile_name, "测试学校");
    T_CHECK(result.applied_count > 5);
    T_STREQ(result.applied[0], "profile_name");
    T_STREQ(result.applied[1], "auth_mode");
    T_CHECK(result.backup_path[0] != '\0');
    {
        char *backup = read_text(result.backup_path);

        T_CHECK(backup != NULL);
        if (backup) {
            T_CHECK(str_contains(backup, "config account 'one'"));
            free(backup);
        }
    }
    text = read_text(config_path);
    T_CHECK(text != NULL);
    if (text) {
        T_CHECK(str_contains(text, "# keep this comment"));
        T_CHECK(str_contains(text, "\toption profile_name '测试学校'"));
        T_CHECK(str_contains(text, "\toption auth_mode 'PEAP'"));
        T_CHECK(str_contains(text, "\toption school_code 'SC1'"));
        T_CHECK(str_contains(text, "\toption sam_port '1812'"));
        T_CHECK(str_contains(text, "\toption dhcp_mode 'before'"));
        T_CHECK(str_contains(text, "\toption dhcp_timeout '30'"));
        T_CHECK(str_contains(text, "\toption dhcp_option82 '1'"));
        T_CHECK(str_contains(text, "\toption ad_timeout '120.5'"));
        T_CHECK(str_contains(text, "config account 'one'"));
        T_CHECK(str_contains(text, "\toption username 'u'"));
        free(text);
    }
    profile_import_result_free(&result);
    profile_free(&p);

    unlink(profile_path);
    unlink(config_path);
    {
        char *backup_pattern = xmalloc(strlen(config_path) + 32);

        /* The timestamped backup name is unknown; scan the directory. */
        (void)backup_pattern;
        free(backup_pattern);
    }
    rmdir(directory);
    free(config_path);
    free(profile_path);
}

void test_profile_run(void)
{
    test_parse();
    test_write_json();
    test_list();
    test_import();
}
