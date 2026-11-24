typedef struct Thing Thing;
Thing *Thing_Create(int size);
void Thing_Destroy(Thing *t);
int Thing_Use(Thing *t);
void log_error(const char *msg);
void *open_thing(const char *name);
