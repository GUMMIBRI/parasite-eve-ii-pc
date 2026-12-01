/* Standalone host tests omit the game pad hook. Tests with their own hook override this one. */
__attribute__((weak)) void Psyz_PadsOverride(int port, char *frame, int length) {
    (void)port;
    (void)frame;
    (void)length;
}
