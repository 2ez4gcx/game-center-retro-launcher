// Hàm bộ nhớ cơ bản mà trình biên dịch có thể tự gọi tới (chép / xóa struct).
typedef unsigned int size_t;

void* memcpy(void* dest, const void* src, size_t count)
{
	unsigned char* d = (unsigned char*)dest;
	const unsigned char* s = (const unsigned char*)src;
	while(count--) *d++ = *s++;
	return dest;
}

void* memset(void* dest, int value, size_t count)
{
	unsigned char* d = (unsigned char*)dest;
	while(count--) *d++ = (unsigned char)value;
	return dest;
}
