#include "test.h"

int test_checks;
int test_failures;

int main(void)
{
    test_json_run();
    test_config_run();
    test_profile_run();
    test_cli_args_run();
    test_status_run();
    test_privateprops_run();
    test_dircomm_run();

    printf("tests: %d checks, %d failures\n", test_checks, test_failures);
    return test_failures == 0 ? 0 : 1;
}
