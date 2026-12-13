
# Compile and install libCSP Python Bindings for GS


## 1. (If using Windows) Initialize serial device in WSL

### A. Install the USB-USART bridge drivers from here:
silabs.com/software-and-tools/usb-to-uart-bridge-vcp-drivers

### B. Install usbipd
```
winget install --interactive --exact dorssel.usbipd-win
```
### C. Check usb devices and note the BUS ID
```
usbipd list
```
### D. (In PWSH as Admin) Bind serial port to WSL
```
usbipd bind --busid BUSID
usbipd attach --wsl --busid BUSID
```
### E. (In WSL) List USB devices:
```
lsusb
```
### F. (In WSL) Find serial device to use in GS code
```
ls /dev/ttyUSB* /dev/ttyACM* 2>/dev/null
```


## 2. Install Python bindings for libCSP (tested using WSL)

### A. Create and start a python venv in your GS folder
```
py -m venv .venv
source .venv/bin/activate
```

### B. Compile the Python bindings from within the libCSP folder


```
python_install_dir=$(python -c 'import os, sys, sysconfig; print(os.path.relpath(sysconfig.get_path("platlib"), sys.prefix))')
```
```
cmake -G Ninja -B builddir \
    -DCSP_ENABLE_PYTHON3_BINDINGS=ON \
    -DCSP_USE_RTABLE=ON \
    -DCMAKE_INSTALL_PREFIX="$VIRTUAL_ENV" \
    -DCSP_PYTHON3_INSTALL_DIR="$python_install_dir" \
    '-DCMAKE_INSTALL_RPATH=$ORIGIN/../..'
```
	
### C. Build them
```
cmake --build builddir
```

### D. Install them into the venv
Adjust python version in the path to the version you're using
```
mkdir -p "$VIRTUAL_ENV/lib/python3.14/site-packages"
cp builddir/libcsp_py3.*.so    "$VIRTUAL_ENV/lib/python3.14/site-packages/"
```
### E. Now they can be imported using
```
import libcsp_py3 as csp
```