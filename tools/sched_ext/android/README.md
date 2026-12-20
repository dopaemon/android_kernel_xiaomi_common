# DoraCore Toolkit cho Android ARM64

Ứng dụng dùng giao diện Android gốc, hỗ trợ tiếng Việt và tiếng Anh cùng hai
giao diện sáng và tối. Bản 2.2.0 giữ mã gói `dev.doracore.scx`. Có thể cài
đè bản SCX 1.0 nếu hai APK dùng cùng khóa ký.

## Cài đặt

1. Dừng SCX bằng chính công cụ đã bật nó trước khi cập nhật hoặc gỡ ứng dụng.
2. Cài APK trên Android 9 trở lên. Khi chưa có root, có thể xem thông tin
   thiết bị, RAM, màn hình và pin mà Android cung cấp.
3. Chọn **Kết nối root** và cấp quyền qua Magisk hoặc KernelSU. App kiểm tra
   `/dev/doracore` hoặc tên kernel DoraCore nếu thiếu thiết bị này. Các mục
   điều chỉnh phụ thuộc vào driver và những tệp kernel cho phép đọc.
4. Từ **Tổng quan**, chọn **Bộ lập lịch** hoặc vào **Hiệu năng** để xem CPU,
   GPU và SCX. Dùng ba mục còn lại ở thanh dưới để chỉnh màn hình, pin và
   hệ thống. Nút thông tin bên cạnh từng tùy chọn giải thích tác dụng.

| Mục | Chức năng trên thiết bị hỗ trợ |
| --- | --- |
| CPU | Governor, xung theo cụm, hispeed, WALT, input boost, CASS và BORE |
| GPU | Xung, tải, nhiệt độ, governor và giới hạn nhiệt Adreno |
| Màn hình | Tần số tự động, linh hoạt hoặc cố định, ép tần số, độ sáng, chạm hai lần |
| Pin | Dòng, áp, công suất, sức khỏe pin, sạc ban đêm và tạm dừng sạc |
| Hệ thống | I/O, TCP, VM, MGLRU, ZRAM, OOM protection, IRQ và SBalance |
| Thông tin thiết bị | ROM, kernel, KernelSU, SUSFS, SELinux, xuất ZIP và xóa cấu hình |

## BORE và SCX

Kernel mặc định dùng BORE. Muốn dùng SCX, chọn một chế độ rồi nhấn **Áp dụng**.
Vtime chia thời gian theo trọng số, FIFO xếp theo thứ tự đến, còn **Từng tác vụ**
chỉ quản lý tác vụ SCHED_EXT. Đây là ba chế độ của cùng loader `scx_simple`.
Chọn **BORE** (hoặc **Mặc định** nếu đã tắt BORE trong CPU) rồi nhấn **Tắt SCX**
để trả quyền lập lịch về kernel. App và module Boot đều không tự khởi chạy SCX.

Đóng ứng dụng không gửi lệnh dừng. App đối chiếu PID, thời điểm khởi chạy
và đường dẫn tệp thực thi trước khi dừng loader. Nếu công cụ khác đã bật
SCX, hãy dùng công cụ đó để dừng. Nhật ký loader nằm trong
`/data/adb/doracore_scx_app/error.log`. Cần kernel có BTF và các tệp
`state`, `root/ops`, `enable_seq` trong `/sys/kernel/sched_ext`.

## Cấu hình và module Boot tùy chọn

Cấu hình dùng chung với [DoraCore Toolkit v2.2](https://github.com/dopaemon/DoraCore-Toolkit/tree/a0e403f708414f3c1fb8d4562bdc3384d5d148c1/doracore_toolkit)
trong `/data/adb/doracore`. Thay đổi thủ công độ sáng và tạm dừng sạc không
được ghi vào cấu hình. **Kiểm tra cấu hình** chỉ đối chiếu các giá trị.
**Áp dụng lại** khôi phục cấu hình đã lưu. **Thông tin thiết bị → Xóa cấu hình
đã lưu** bỏ giới hạn tần số quét và xóa cấu hình dùng chung. Khởi động lại để
trở về mặc định của kernel.

Nếu đang dùng module Toolkit gốc, giữ module đó. Nếu cần tự áp dụng sau khi
khởi động mà chưa có module gốc, chọn **Thông tin thiết bị → Xuất module
khởi động**. Cài ZIP qua Magisk hoặc KernelSU rồi khởi động lại. App chỉ lưu
ZIP vào vị trí bạn chọn. Module gốc được ưu tiên nếu cả hai cùng hoạt động.

- Cả hai module cần `/dev/doracore`. Tính năng ép tần số cho mọi ứng dụng
  cần `resetprop` trước khi SurfaceFlinger khởi chạy. Khởi động lại sau khi đổi.
- Module Boot dùng BusyBox của Magisk hoặc KernelSU để theo dõi thay đổi
  cài đặt màn hình của người dùng chính. Bỏ module này vẫn giữ cấu hình chung.
  Trình gỡ của module gốc có thể xóa thư mục cấu hình.
- Nếu chỉ dùng APK, chọn **Áp dụng lại** khi cần sau khi khởi động.

## Build và kiểm tra

Dùng JDK 17, Android SDK 36 và Gradle Wrapper 9.3.1. Chạy từ thư mục này.

```sh
./gradlew :app:assembleDebug :app:assembleRelease :app:lintRelease
```

APK nằm trong `app/build/outputs/apk/`. Ký bản release bằng khóa riêng trước
khi cài. Gói Boot được tạo ở `app/build/generated/bootAssets/DoraCore-Toolkit-Boot.zip`
và đóng kèm trong APK. Xem [bộ thử QEMU](tests/README.md) để chạy backend từ
APK đã ký trên một kernel ARM64.

Gradle kiểm tra SHA-256 của `prebuilts/arm64-v8a/scx_simple` rồi đóng gói
thành `lib/arm64-v8a/libscx_simple.so`. Mã nguồn loader và BPF nằm trong
[tools/sched_ext](../) ở commit `dbd4cbb5081e`. Lệnh biên dịch được ghi trong
[app/build.gradle](app/build.gradle). Để dùng loader tĩnh ARM64 tự build với
BTF của kernel đích, chạy lệnh sau.

```sh
./gradlew -PscxLoader=/path/to/scx_simple :app:assembleDebug
```

Giao diện chuyển các chức năng WebUI từ dự án của dopaemon sang Android.
Nội dung trợ giúp và chuỗi dịch xuất phát từ `webroot/app.js`. Phần điều khiển
và khởi động được điều chỉnh từ `dc.sh`, `post-fs-data.sh` và `service.sh`
tại commit `a0e403f708414f3c1fb8d4562bdc3384d5d148c1` của dự án trên.
