#if defined _sparta_hitboxes_public_included
    #endinput
#endif
#define _sparta_hitboxes_public_included

#pragma reqlib sparta_hitboxes_public
#if !defined AMXMODX_NOAUTOLOAD
    #pragma loadlib sparta_hitboxes_public
#endif

// Returns the number of validated sequences, or 0 if the pinned asset cannot be used.
native sparta_hbp_inspect(const model[], const bundle_sha256[], sequence = 0);
