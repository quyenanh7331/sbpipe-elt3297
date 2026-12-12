# sbpipe – Lập trình điều khiển thiết bị

Driver ký tự Linux với hai FIFO độc lập, hỗ trợ ghi nguyên tử đến 64 byte, đọc/ghi chặn, O_NONBLOCK và poll.

## Môi trường

Ubuntu 24.04 x86-64, kernel 7.0.0-44-generic. Dùng kernel và headers cùng phiên bản. Script khởi động máy ảo QEMU x86-64 qua TCG với 4 vCPU, 1 GiB RAM và initramfs BusyBox. Không cần nạp module trên máy chính.

```bash
git clone https://github.com/quyenanh7331/sbpipe-elt3297.git
cd sbpipe-elt3297
uname -r
sudo apt install build-essential gcc-13 linux-headers-$(uname -r) busybox-static cpio qemu-system-x86
```

## Biên dịch và chạy

Chạy từ thư mục gốc. Dùng bash build.sh nếu chỉ cần biên dịch. Lệnh sau tự biên dịch lại và chạy toàn bộ bài kiểm thử khi có quyền đọc /boot/vmlinuz-$(uname -r).

```bash
bash run.sh
echo $?
```

Nếu ảnh kernel chỉ cho phép root đọc, sao chép ảnh vào thư mục làm việc rồi chỉ định đường dẫn.

```bash
mkdir -p build/kernel
sudo cat "/boot/vmlinuz-$(uname -r)" > build/kernel/kernel
KERNEL="$PWD/build/kernel/kernel" bash run.sh
echo $?
```

## Đọc kết quả

- sbpipe.c và Makefile là nguồn module. build.sh sao chép vào build/driver và tạo build/good.ko, build/buggy.ko cùng chương trình build/test từ test.c.
- init chạy trong máy ảo. Bản buggy cố ý giữ mutex khi chờ. TC05 phải bị dừng sau 5 giây ở bản này để MUT01 đạt. Không nạp bản lỗi trên máy chính.
- Bản đúng chạy các ca chức năng với 128 byte. TC14 dùng FIFO 4096 byte với 4 luồng ghi và 4 luồng đọc trong ít nhất 60 giây. Mỗi bản ghi 64 byte được kiểm tra nội dung và số thứ tự.
- Thành công khi run.sh trả 0 và results/test.log có FINAL_EXIT_CODE=0. TC14 phải có missing=0, duplicate=0, corrupt=0. TC17 kiểm tra dmesg từ SBPIPE_START.
- results/build.log, results/serial.log, results/test.log và results/dmesg.log được ghi lại sau mỗi lần chạy. Sao lưu thư mục results trước khi chạy lại nếu cần giữ số liệu cũ.
