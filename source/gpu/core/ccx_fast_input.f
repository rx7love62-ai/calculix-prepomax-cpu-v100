!     Exact original internal READ fallbacks, also used as the oracle.
      subroutine ccx_original_i10(text,value,istat)
      implicit none
      character*(*) text
      integer value,istat
      read(text(1:10),'(i10)',iostat=istat) value
      end

      subroutine ccx_original_f20(text,value,istat)
      implicit none
      character*(*) text
      integer istat
      real*8 value
      read(text(1:20),'(f20.0)',iostat=istat) value
      end
