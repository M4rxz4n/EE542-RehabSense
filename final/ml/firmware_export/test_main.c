#include <stdio.h>
#include "rehab_ml_model.h"
int main(void){ float x[RML_N_FEATURES], p[RML_N_CLASSES];
  FILE *f = fopen("test_X.txt","r");
  while (1) { for (int i=0;i<RML_N_FEATURES;i++) if (fscanf(f,"%f",&x[i])!=1) return 0;
    int k = rehab_ml_predict(x,p); printf("%d",k);
    for (int c=0;c<RML_N_CLASSES;c++) printf(" %.6f",p[c]); printf("\n"); } }
