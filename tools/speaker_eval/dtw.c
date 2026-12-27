#include <math.h>
#include <stdlib.h>
double dtw(const double* a,int n,const double* b,int m,int d){
  double *p=malloc((m+1)*8),*c=malloc((m+1)*8); for(int j=0;j<=m;j++)p[j]=INFINITY; p[0]=0;
  for(int i=0;i<n;i++){ c[0]=INFINITY; for(int j=0;j<m;j++){ double s=0; for(int k=0;k<d;k++){double v=a[i*d+k]-b[j*d+k];s+=v*v;}
      double best=p[j]; if(p[j+1]<best)best=p[j+1]; if(c[j]<best)best=c[j]; c[j+1]=best+sqrt(s);} double*t=p;p=c;c=t; }
  double r=p[m]/(n+m); free(p); free(c); return r; }
