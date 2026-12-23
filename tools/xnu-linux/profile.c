/* libcc_kext.a's two profile functions that bsd/dev and osfmk refer to: this kernel has no profile counters to hand out */
unsigned long long __llvm_profile_get_size_for_buffer_internal(void);
int __llvm_profile_write_buffer_internal(void);

unsigned long long
__llvm_profile_get_size_for_buffer_internal(void)
{
	return 0;
}

int
__llvm_profile_write_buffer_internal(void)
{
	return -1;
}
