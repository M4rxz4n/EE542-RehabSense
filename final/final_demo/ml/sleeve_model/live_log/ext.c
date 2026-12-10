#include "rehab_ml.h"
int feats(const float*s,int n,int begin,float*f){rml_reset();for(int i=0;i<n;i++){rml_push((const rml_sample_t*)(s+8*i));if(i==begin)rml_rep_begin();}return rml_rep_end(0,f);}
