import hashlib

DL_FFT_VERSION = "0.8.0"
DL_FFT_URL = (
    "https://components-file.espressif.com/components/espressif/dl_fft/"
    f"{DL_FFT_VERSION}/espressif__dl_fft-v{DL_FFT_VERSION}.zip"
)

PATCHES = [
    (
        "base/dl_fft_table.c",
        """static void __attribute__((constructor)) dl_fft_table_lock_init(void)
{
    _lock_init(&s_lock);
}
""",
        """static void __attribute__((constructor)) dl_fft_table_lock_init(void)
{
    _lock_init(&s_lock);
}

static void __attribute__((destructor)) dl_fft_table_lock_deinit(void)
{
    _lock_acquire(&s_lock);
    while (s_list) {
        dl_fft_table_node_t *victim = s_list;
        s_list = victim->next;
        heap_caps_free(victim->data);
        heap_caps_free(victim);
    }
    _lock_release(&s_lock);
    _lock_close(&s_lock);
}
""",
    ),
]

PATCH_STAMP = "v1:{}:{}".format(
    DL_FFT_VERSION,
    hashlib.sha256("\0".join(part for patch in PATCHES for part in patch).encode()).hexdigest()[:16],
)
