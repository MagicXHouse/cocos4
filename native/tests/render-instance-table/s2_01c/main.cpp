// Standalone executable. Do not link the 01b tests into this target.
int runIndependentChecks(int argc, char **argv);

int main(int argc, char **argv) {
    return runIndependentChecks(argc, argv);
}
