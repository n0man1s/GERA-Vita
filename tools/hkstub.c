/* Host-tool stubs for the placed objects' Havok bodies (eagl_hk.c is not linked into the host checks) */
#include <stdint.h>
void hk_body_remove(int id) { (void)id; }
int  hk_keyed_body_create(const float M[16], const uint8_t *mcd, uint32_t size, uint32_t layer) { (void)M; (void)mcd; (void)size; (void)layer; return -1; }
void hk_keyed_drive(int id, const float M[16], float invdt) { (void)id; (void)M; (void)invdt; }
/* (the composites' ragdoll, eagl_obj.c: no dynamic bodies in the stubbed checks) */
int  hk_part_make_dynamic(int id, float mass, uint32_t layer) { (void)id; (void)mass; (void)layer; return -1; }
void hk_body_add_torque(int id, const float t[3]) { (void)id; (void)t; }
void hk_body_set_layer(int id, uint32_t layer) { (void)id; (void)layer; }
void hk_body_linear_impulse(int id, const float J[3]) { (void)id; (void)J; }
void hk_body_matrix(int id, float M[16]) { (void)id; for (int i = 0; i < 16; i++) M[i] = i % 5 == 0; }
float hk_body_mass(int id) { (void)id; return 0.0f; }
int  hk_body_state(int id, float pos[3], float vel[3], float angvel[3], int *npoints) { (void)id; (void)pos; (void)vel; (void)angvel; (void)npoints; return 0; }
int  hk_keyed_info(int id, float bmin[3], float bmax[3], int kinds[3], int *moving) { (void)id; (void)bmin; (void)bmax; (void)kinds; (void)moving; return 0; }
/* (the CharacterProxy objects' proxy, eagl_proxy.c: not stepped in the stubbed checks) */
struct HkpProxy;
void hkp_init_box(struct HkpProxy *p, const float pos[3], const float half[3], const float R[9], uint32_t layer) { (void)p; (void)pos; (void)half; (void)R; (void)layer; }
