#include <filesystem>
#include <fstream>
// Opt-in local research snapshots. Never enabled by the normal launcher.
struct CaptureState{
 unsigned capture_index=0;std::filesystem::path capture_prefix;
 template<class T> static void write(std::ofstream& f,const T* p,size_t count){f.write(reinterpret_cast<const char*>(p),count*sizeof(T));if(!f)throw std::runtime_error("Snapshot write failed");}
 void capture_matrix(int n,const std::vector<int>& row,const std::vector<int>& col,const std::vector<double>& values){
  capture_prefix.clear();const char* dir=std::getenv("CCX_V100_CAPTURE_DIR");if(!dir||!*dir)return;
  const char* lim=std::getenv("CCX_V100_CAPTURE_LIMIT");int limit=lim?std::atoi(lim):2;if(limit<1||limit>8)throw std::runtime_error("Invalid snapshot limit");
  if(capture_index>=unsigned(limit))return;
  std::filesystem::path folder(dir);std::filesystem::create_directories(folder);
  capture_prefix=folder/("matrix_"+std::to_string(++capture_index));auto path=capture_prefix;path+=".bin";
  if(std::filesystem::exists(path))throw std::runtime_error("Refusing to replace an existing matrix snapshot");
  std::ofstream f(path,std::ios::binary);const uint64_t header[]={0x315253434E303031ULL,uint64_t(n),uint64_t(col.size())};write(f,header,3);write(f,row.data(),row.size());write(f,col.data(),col.size());write(f,values.data(),values.size());
 }
 void capture_vector(const char* suffix,int rhs,const double* v){
  if(capture_prefix.empty())return;auto path=capture_prefix;path+=suffix;if(std::filesystem::exists(path))return;
  std::ifstream m(capture_prefix.string()+".bin",std::ios::binary);uint64_t header[3]{};m.read(reinterpret_cast<char*>(header),sizeof(header));if(!m)throw std::runtime_error("Cannot read snapshot header");
  std::ofstream f(path,std::ios::binary);const uint64_t dims[]={header[1],uint64_t(rhs)};write(f,dims,2);write(f,v,size_t(header[1])*rhs);
 }
 void capture_rhs(int rhs,const double* b){capture_vector("_rhs.bin",rhs,b);}
 void capture_solution(int rhs,const double* x){capture_vector("_solution.bin",rhs,x);}
};
