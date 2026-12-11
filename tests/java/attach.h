/*
 * The host's side of attach mode for Java (conformance.h, UGLY_TEST_ATTACH):
 * the test creates the JVM itself before the language loads, as a program
 * with a JVM embedded would, with ugly.jar and the fixtures on its class
 * path; the plugin finds that JVM and attaches to it. One JVM per process,
 * never destroyed: every "interpreter" here is that one, as its JNIEnv on
 * this thread.
 */
#include <jni.h>

static JavaVM *attach_jvm ;
static JNIEnv *attach_env ;


/* ugly.jar is beside the plugin: in the first directory of UGLY_PLUGIN_PATH that has it. */
static void attach_ugly_jar(char *out, size_t size){
	const char *path = getenv("UGLY_PLUGIN_PATH") ;
	char *search = strdup(path != NULL ? path : "") ;
	char *save = NULL, *dir ;
	out[0] = '\0' ;
	for (dir = strtok_r(search, ":", &save) ; (dir != NULL)&&(out[0] == '\0') ; dir = strtok_r(NULL, ":", &save)){
		snprintf(out, size, "%s/ugly.jar", dir) ;
		FILE *f = fopen(out, "rb") ;
		if (f == NULL){
			out[0] = '\0' ;
		}
		else {
			fclose(f) ;
		}
	}
	free(search) ;
}


/*
 * The JVM's own output goes to stderr, out of the TAP stream: -Xcheck:jni's
 * signal checker prints "handler modified" warnings at exit. A JNI warning
 * about the plugin's calls fails the test (attach_stop).
 */
static int attach_jni_warned ;

static jint JNICALL attach_vm_print(FILE *f, const char *fmt, va_list ap){
	(void)f ;
	char buf[1024] ;
	int n = vsnprintf(buf, sizeof(buf), fmt, ap) ;
	if (strstr(buf, "WARNING in native method") != NULL){
		attach_jni_warned = 1 ;
	}
	fputs(buf, stderr) ;
	return n ;
}


/* Before the language loads: the host's JVM. ugly.embedded: the natives are the plugin's, not the binding's. */
T_FN void attach_start(void){
	if (attach_jvm != NULL){
		return ;
	}
	char jar[4096], cp[8192] ;
	attach_ugly_jar(jar, sizeof(jar)) ;
	const char *extra = getenv("UGLY_JAVA_CLASSPATH") ;
	snprintf(cp, sizeof(cp), "-Djava.class.path=%s%s%s", jar, extra ? ":" : "", extra ? extra : "") ;
	JavaVMOption options[5] ;
	memset(options, 0, sizeof(options)) ;
	int n = 0 ;
	options[n++].optionString = cp ;
	options[n++].optionString = "-Xrs" ;
	options[n++].optionString = "-Dugly.embedded=true" ;
	options[n].optionString = "vfprintf" ;
	options[n++].extraInfo = (void *)attach_vm_print ;
	const char *check = getenv("UGLY_JAVA_CHECK") ;
	if ((check != NULL)&&(*check != '\0')){
		options[n++].optionString = "-Xcheck:jni" ;
	}
	JavaVMInitArgs args ;
	args.version = JNI_VERSION_10 ;
	args.nOptions = n ;
	args.options = options ;
	args.ignoreUnrecognized = JNI_FALSE ;
	if (JNI_CreateJavaVM(&attach_jvm, (void **)&attach_env, &args) != JNI_OK){
		printf("Bail out! the host can't create its JVM\n") ;
		exit(1) ;
	}
}


T_FN void attach_stop(void){
	if (attach_jni_warned){
		diag("the JVM warned about a JNI call") ;
		t_failed++ ;
	}
}


T_FN void *attach_new(void){
	return attach_env ;
}


T_FN void attach_free(void *native){
	(void)native ;
}
