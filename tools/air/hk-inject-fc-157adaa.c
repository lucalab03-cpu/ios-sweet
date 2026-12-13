/*
 * HakiOS-MTK's function-constant hooks (camtl=1) as their userland/src/inject.c has them at commit 157adaa
 * (github.com/oosexgang/xnu-kernel-mtk-helio, branch mali-native, 2026-11-14; MIT), the lines from
 * "typedef struct { unsigned long location, length; } NSRangeLike;" to the end of specialize_without_apple(),
 * unchanged. Kept here because air-ios.yml checks out their main at fa0e15f, whose copy lacks what 157adaa added:
 * values handed over in a copy keep what was set on them (copyWithZone:), so does a descriptor
 * (setConstantValues:), and "!!fc" lines say how many values reached each function. ios-sweet's patch-air.py
 * (plugin step, air21) makes sweet_air_specialize.c of this file.
 */
typedef struct { unsigned long location, length; } NSRangeLike;

static void (*orig_set_constant_index)(id, SEL, const void *, unsigned long, unsigned long);
static void (*orig_set_constant_name)(id, SEL, const void *, unsigned long, id);
static void (*orig_set_constant_range)(id, SEL, const void *, unsigned long, NSRangeLike);

static size_t
constant_size(unsigned long type)
{
	struct { unsigned long first, elem; } groups[] = {
		{ 3, 4 } /* Float */, { 16, 2 } /* Half */, { 29, 4 } /* Int */, { 33, 4 } /* UInt */,
		{ 37, 2 } /* Short */, { 41, 2 } /* UShort */, { 45, 1 } /* Char */, { 49, 1 } /* UChar */,
		{ 53, 1 } /* Bool */,
	};

	for (unsigned i = 0; i < sizeof(groups) / sizeof(groups[0]); i++) {
		if (type >= groups[i].first && type < groups[i].first + 4) {
			return groups[i].elem * (type - groups[i].first + 1);
		}
	}
	return type == 81 || type == 85 ? 8 : 0;        /* Long, ULong */
}

/*
 * "!!fc ..." into the host's kept lines (kern.hakios.say), the first 12 of them in each process: which way the values came
 * and whether they reached the function. The 27 release's window server built every pipeline of its
 * uber shader with no constant at all (run 62: rwm_capture= of PBGRABsovXmw_TimgA3Xhf_Ialp had no
 * "cap fconst" line), so every layer's image, count and blend were zero and no image was drawn.
 */
static void
fc_note(const char *format, ...)
{
	static unsigned said;
	char line[200] = "!!fc ";
	va_list arguments;

	if (said >= 12) {
		return;
	}
	said++;
	va_start(arguments, format);
	vsnprintf(line + 5, sizeof(line) - 5, format, arguments);
	va_end(arguments);
	sysctlbyname("kern.hakios.say", NULL, NULL, line, strlen(line));
}

/* what keep_constant kept on a values object, or on a descriptor its values were handed to, or nil */
static id
kept_of(id object)
{
	return object != nil ? objc_getAssociatedObject(object, sel_registerName("hakiosConstantValues")) : nil;
}

static void
keep_constant(id values, id key, const void *value, unsigned long type)
{
	SEL slot = sel_registerName("hakiosConstantValues");
	id kept = objc_getAssociatedObject(values, slot);
	uint64_t bits = 0;
	size_t size = constant_size(type);
	static unsigned seen;

	if (value == NULL || size == 0) {
		return;
	}
	if (seen++ == 0) {
		fc_note("first value kept, on a %s", class_getName(object_getClass(values)));
	}
	memcpy(&bits, value, size < 8 ? size : 8);
	if (kept == nil) {
		kept = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("NSMutableDictionary"), sel_registerName("new"));
		objc_setAssociatedObject(values, slot, kept, OBJC_ASSOCIATION_RETAIN);
		((void (*)(id, SEL))objc_msgSend)(kept, sel_registerName("release"));
	}
	((void (*)(id, SEL, id, id))objc_msgSend)(kept, sel_registerName("setObject:forKey:"),
	    ((id (*)(id, SEL, unsigned long long))objc_msgSend)((id)objc_getClass("NSNumber"),
	    sel_registerName("numberWithUnsignedLongLong:"), bits), key);
}

static id
constant_number(unsigned long n)
{
	return ((id (*)(id, SEL, unsigned long))objc_msgSend)((id)objc_getClass("NSNumber"),
	    sel_registerName("numberWithUnsignedLong:"), n);
}

static void
my_set_constant_index(id values, SEL selector, const void *value, unsigned long type, unsigned long index)
{
	keep_constant(values, constant_number(index), value, type);
	if (type == 51 && value != NULL) {
		uint8_t four[4] = { ((const uint8_t *)value)[0], ((const uint8_t *)value)[1],
		    ((const uint8_t *)value)[2], 0 };

		orig_set_constant_index(values, selector, four, 52, index);
		return;
	}
	orig_set_constant_index(values, selector, value, type, index);
}

static void
my_set_constant_name(id values, SEL selector, const void *value, unsigned long type, id name)
{
	keep_constant(values, name, value, type);
	if (type == 51 && value != NULL) {
		uint8_t four[4] = { ((const uint8_t *)value)[0], ((const uint8_t *)value)[1],
		    ((const uint8_t *)value)[2], 0 };

		orig_set_constant_name(values, selector, four, 52, name);
		return;
	}
	orig_set_constant_name(values, selector, value, type, name);
}

static void
my_set_constant_range(id values, SEL selector, const void *value, unsigned long type, NSRangeLike range)
{
	size_t size = constant_size(type);

	for (unsigned long i = 0; value != NULL && size != 0 && i < range.length; i++) {
		keep_constant(values, constant_number(range.location + i), (const uint8_t *)value + i * size, type);
	}
	orig_set_constant_range(values, selector, value, type, range);
}

/*
 * A copy of a values object carries what was kept on the original: an associated object is not copied
 * with it, and MTLFunctionDescriptor's constantValues is a copying property, so values handed to a
 * descriptor would arrive at -newFunctionWithDescriptor:error: with nothing kept on them. A mutable
 * copy of the dictionary, since a value set on the copy afterwards must not change the original's.
 */
static id (*orig_values_copy)(id, SEL, void *);

static id
my_values_copy(id values, SEL selector, void *zone)
{
	id copy = orig_values_copy(values, selector, zone);
	id kept = kept_of(values);

	if (copy != nil && copy != values && kept != nil) {
		id mine = ((id (*)(id, SEL))objc_msgSend)(kept, sel_registerName("mutableCopy"));

		objc_setAssociatedObject(copy, sel_registerName("hakiosConstantValues"), mine, OBJC_ASSOCIATION_RETAIN);
		((void (*)(id, SEL))objc_msgSend)(mine, sel_registerName("release"));
	}
	return copy;
}

/*
 * -[MTLFunctionDescriptor setConstantValues:]: what is kept on the values is kept on the descriptor too,
 * for a descriptor that stores the values in some form of its own and answers constantValues with
 * another object. Every class with its own implementation is hooked, its original beside it.
 */
static struct { Class cls; IMP imp; } descriptor_setters[4];
static unsigned descriptor_setter_count;

static void
my_descriptor_set_values(id descriptor, SEL selector, id values)
{
	/* the class whose original runs now on this thread: a subclass's original that calls super comes
	   back here, and goes on from the class above it, as super would */
	static __thread Class running;
	Class saved = running;
	id kept = kept_of(values);

	objc_setAssociatedObject(descriptor, sel_registerName("hakiosConstantValues"), kept, OBJC_ASSOCIATION_RETAIN);
	for (Class cls = saved != Nil ? class_getSuperclass(saved) : object_getClass(descriptor); cls != Nil;
	     cls = class_getSuperclass(cls)) {
		for (unsigned i = 0; i < descriptor_setter_count; i++) {
			if (descriptor_setters[i].cls == cls) {
				running = cls;
				((void (*)(id, SEL, id))descriptor_setters[i].imp)(descriptor, selector, values);
				running = saved;
				return;
			}
		}
	}
}

static int
hook_descriptor_setters(void)
{
	static const char *const names[] = { "MTLFunctionDescriptor", "MTLFunctionDescriptorInternal",
		"MTLIntersectionFunctionDescriptor" };
	SEL selector = sel_registerName("setConstantValues:");
	int hooked = 0;

	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]) && descriptor_setter_count < 4; i++) {
		Class cls = objc_getClass(names[i]);
		unsigned n = 0;
		Method *methods = cls != Nil ? class_copyMethodList(cls, &n) : NULL;

		for (unsigned k = 0; k < n; k++) {
			if (method_getName(methods[k]) == selector) {
				descriptor_setters[descriptor_setter_count].cls = cls;
				descriptor_setters[descriptor_setter_count++].imp =
				    method_setImplementation(methods[k], (IMP)my_descriptor_set_values);
				hooked++;
			}
		}
		free(methods);
	}
	return hooked;
}

/* the plain function, with the values CoreAnimation set (`kept`, keep_constant's) kept on it by Metal's index */
static id
plain_function(id library, id name, id kept, id values)
{
	id function = ((id (*)(id, SEL, id))objc_msgSend)(library, sel_registerName("newFunctionWithName:"), name);
	const char *text = name != nil ? ((const char *(*)(id, SEL))objc_msgSend)(name, sel_registerName("UTF8String")) : "?";

	if (function == nil || kept == nil) {
		if (function != nil && values != nil) {
			fc_note("%s: its values (a %s) carry nothing kept", text, class_getName(object_getClass(values)));
		}
		return function;
	}
	id by_index = ((id (*)(id, SEL))objc_msgSend)((id)objc_getClass("NSMutableDictionary"), sel_registerName("new"));
	id constants = ((id (*)(id, SEL))objc_msgSend)(function, sel_registerName("functionConstantsDictionary"));
	id keys = ((id (*)(id, SEL))objc_msgSend)(kept, sel_registerName("allKeys"));
	unsigned long n = ((unsigned long (*)(id, SEL))objc_msgSend)(keys, sel_registerName("count"));
	unsigned named = 0, unknown = 0;
	/*
	 * fc_generic: the 27 release's uber shaders (fixed_frag_lph_*) with it set turn every feature on and read
	 * the layer's configuration while they run -- the pipeline CoreAnimation draws with at once while Apple's
	 * compiler makes the specialized ones in the background. Here it is the whole shader: fixed_frag_lph_cpf
	 * came to 31588 Mali instructions and took 138 s to build, twice, with nothing on the screen meanwhile
	 * (run 64). So it is made 0: the pipeline is built from the constants it was given, as every pipeline was
	 * while no constant arrived (run 62, under a second each). Boot-arg rwm_generic=1 keeps CoreAnimation's.
	 */
	static int keep_generic = -1;

	if (keep_generic < 0) {
		char arguments[1024] = "";
		size_t size = sizeof(arguments) - 1;

		keep_generic = sysctlbyname("kern.bootargs", arguments, &size, NULL, 0) == 0 &&
		    strstr(arguments, "rwm_generic=1") != NULL;
	}

	for (unsigned long i = 0; i < n; i++) {
		id key = ((id (*)(id, SEL, unsigned long))objc_msgSend)(keys, sel_registerName("objectAtIndex:"), i);
		id value = ((id (*)(id, SEL, id))objc_msgSend)(kept, sel_registerName("objectForKey:"), key);

		if (((BOOL (*)(id, SEL, Class))objc_msgSend)(key, sel_registerName("isKindOfClass:"), objc_getClass("NSString"))) {
			id constant = constants ? ((id (*)(id, SEL, id))objc_msgSend)(constants, sel_registerName("objectForKey:"), key) : nil;
			const char *key_text = ((const char *(*)(id, SEL))objc_msgSend)(key, sel_registerName("UTF8String"));

			if (!keep_generic && key_text != NULL && strcmp(key_text, "fc_generic") == 0 &&
			    ((unsigned long long (*)(id, SEL))objc_msgSend)(value, sel_registerName("unsignedLongLongValue")) != 0) {
				static unsigned said_generic;

				value = ((id (*)(id, SEL, unsigned long long))objc_msgSend)((id)objc_getClass("NSNumber"),
				    sel_registerName("numberWithUnsignedLongLong:"), 0ull);
				if (said_generic++ < 4) {
					fc_note("%s: fc_generic made 0 (rwm_generic=1 keeps it)", text);
				}
			}
			named++;
			if (constant == nil) {
				unknown++;
				continue;
			}
			key = constant_number(((unsigned long (*)(id, SEL))objc_msgSend)(constant, sel_registerName("index")));
		}
		((void (*)(id, SEL, id, id))objc_msgSend)(by_index, sel_registerName("setObject:forKey:"), value, key);
	}
	fc_note("%s: %lu values, %u by name, %u of those not in the function (%s)", text, n, named, unknown,
	    constants != nil ? "it has a list" : "it has no list");
	objc_setAssociatedObject(function, sel_registerName("hakiosFunctionConstants"), by_index, OBJC_ASSOCIATION_RETAIN);
	((void (*)(id, SEL))objc_msgSend)(by_index, sel_registerName("release"));
	return function;
}

static id
my_new_function_values_error(id library, SEL selector, id name, id values, id *error)
{
	(void)selector;
	id function = plain_function(library, name, kept_of(values), values);

	if (function == nil && error != NULL) {
		*error = nil;
	}
	return function;
}

static void
my_new_function_values_handler(id library, SEL selector, id name, id values, void (^handler)(id, id))
{
	(void)selector;
	id function = plain_function(library, name, kept_of(values), values);

	handler(function, nil);
	if (function != nil) {
		((void (*)(id, SEL))objc_msgSend)(function, sel_registerName("release"));
	}
}

/* -newFunctionWithDescriptor:error:, which is what QuartzCore 16.5 sends: the descriptor carries
   the name and the constant values. Every class that implements it is hooked, its own
   implementation kept beside it. */
static struct { Class cls; IMP imp; } descriptor_originals[16];
static unsigned descriptor_original_count;

static id
my_new_function_descriptor(id library, SEL selector, id descriptor, id *error)
{
	id name = ((id (*)(id, SEL))objc_msgSend)(descriptor, sel_registerName("name"));
	id values = ((id (*)(id, SEL))objc_msgSend)(descriptor, sel_registerName("constantValues"));
	id kept = kept_of(values) != nil ? kept_of(values) : kept_of(descriptor);
	Class cls = object_getClass(library);

	if (name != nil && (values != nil || kept != nil)) {
		id function = plain_function(library, name, kept, values);

		if (function != nil || error == NULL) {
			return function;
		}
	}
	for (; cls != Nil; cls = class_getSuperclass(cls)) {
		for (unsigned i = 0; i < descriptor_original_count; i++) {
			if (descriptor_originals[i].cls == cls) {
				return ((id (*)(id, SEL, id, id *))descriptor_originals[i].imp)(library, selector, descriptor, error);
			}
		}
	}
	return nil;
}

static int
hook_function_descriptors(void)
{
	SEL selector = sel_registerName("newFunctionWithDescriptor:error:");
	Protocol *protocol = objc_getProtocol("MTLLibrary");
	unsigned count = 0;
	Class *classes = objc_copyClassList(&count);
	int hooked = 0;

	for (unsigned i = 0; classes != NULL && i < count && descriptor_original_count < 16; i++) {
		unsigned n = 0;
		Method *methods;

		if (protocol != NULL && !class_conformsToProtocol(classes[i], protocol)) {
			continue;
		}
		methods = class_copyMethodList(classes[i], &n);
		for (unsigned k = 0; k < n; k++) {
			if (method_getName(methods[k]) == selector) {
				descriptor_originals[descriptor_original_count].cls = classes[i];
				descriptor_originals[descriptor_original_count++].imp =
				    method_setImplementation(methods[k], (IMP)my_new_function_descriptor);
				say("hakios: camtl=1: -[%s newFunctionWithDescriptor:error:] specializes without Apple\n",
				    class_getName(classes[i]));
				hooked++;
			}
		}
		free(methods);
	}
	free(classes);
	return hooked;
}

static void
specialize_without_apple(void)
{
	Class values = objc_getClass("MTLFunctionConstantValuesInternal");
	Class library = objc_getClass("_MTLLibrary");
	Method m;
	int done = 0;

	if (values == Nil) {
		values = objc_getClass("MTLFunctionConstantValues");
	}
	if ((m = class_getInstanceMethod(values, sel_registerName("setConstantValue:type:atIndex:"))) != NULL) {
		orig_set_constant_index = (void (*)(id, SEL, const void *, unsigned long, unsigned long))method_getImplementation(m);
		method_setImplementation(m, (IMP)my_set_constant_index);
		done++;
	}
	if ((m = class_getInstanceMethod(values, sel_registerName("setConstantValue:type:withName:"))) != NULL) {
		orig_set_constant_name = (void (*)(id, SEL, const void *, unsigned long, id))method_getImplementation(m);
		method_setImplementation(m, (IMP)my_set_constant_name);
		done++;
	}
	if ((m = class_getInstanceMethod(values, sel_registerName("setConstantValues:type:withRange:"))) != NULL) {
		orig_set_constant_range = (void (*)(id, SEL, const void *, unsigned long, NSRangeLike))method_getImplementation(m);
		method_setImplementation(m, (IMP)my_set_constant_range);
		done++;
	}
	if ((m = class_getInstanceMethod(values, sel_registerName("copyWithZone:"))) != NULL) {
		orig_values_copy = (id (*)(id, SEL, void *))method_getImplementation(m);
		method_setImplementation(m, (IMP)my_values_copy);
		done++;
	}
	done += hook_descriptor_setters();
	if (library != Nil &&
	    (m = class_getInstanceMethod(library, sel_registerName("newFunctionWithName:constantValues:error:"))) != NULL) {
		method_setImplementation(m, (IMP)my_new_function_values_error);
		done++;
	}
	if (library != Nil &&
	    (m = class_getInstanceMethod(library, sel_registerName("newFunctionWithName:constantValues:completionHandler:"))) != NULL) {
		method_setImplementation(m, (IMP)my_new_function_values_handler);
		done++;
	}
	done += hook_function_descriptors();
	say("hakios: camtl=1: functions are specialized by the compiler library, not by Apple (%d hooks)\n", done);
}
