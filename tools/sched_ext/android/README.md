# DoraCore Toolkit cho Android ARM64

Giao diện Flutter có hai chế độ sáng và tối, hỗ trợ tiếng Việt và tiếng Anh.
Mở **Tùy chỉnh** bằng nút bánh răng để đổi ngôn ngữ và giao diện.
Bản 4.0.0 giữ mã gói `dev.doracore.scx`. Có thể cài đè bản SCX 1.0 hoặc
Toolkit 2.2.0 và 3.0.0 nếu các APK dùng cùng khóa ký.

Màn hình **Tổng quan** cập nhật RAM đang dùng, mức pin và nhiệt độ pin khi
app đang mở. Chạm vào từng đồng hồ để xem chi tiết. Mở app không tự thay đổi xung nhịp hay bộ lập lịch.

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
| CPU | Governor, xung theo cụm, hispeed, WALT theo cụm và từng CPU, input boost, CASS và BORE |
| Thiết bị nhập | Độ trễ mở mic LPASS và vùng chống chạm nhầm FTS trong Tinh chỉnh |
| GPU | Xung, tải, nhiệt độ, governor, hàng đợi Adreno và DCVS khi có driver hỗ trợ |
| Màn hình | Tần số tự động, linh hoạt hoặc cố định, ép tần số, độ sáng, chạm hai lần |
| Pin | Dòng, áp, công suất, sức khỏe pin, sạc ban đêm và tạm dừng sạc |
| Hệ thống | I/O, TCP, VM, MGLRU, ZRAM, OOM protection, IRQ và SBalance |
| Thông tin thiết bị | ROM, kernel, KernelSU, SUSFS, SELinux, xuất ZIP và xóa cấu hình |

## Trò chơi

Vào **Tổng quan → Trò chơi** để xem các mục về khung hình, tác vụ, cảm ứng
và kết nối. Bảng thời gian khung hình tính 1.000 ms chia cho FPS.
Thay đổi FPS trên bảng chỉ để xem thời gian tương ứng. Kết nối root
để kiểm tra các mục có trên máy. App yêu cầu xác nhận riêng trước khi ghi.

## Khám phá kernel

Mở **Tổng quan → Khám phá kernel**. Chạm **Đổi mục** để chọn nguồn, sau đó
tìm theo tên hoặc đường dẫn. **Tinh chỉnh nâng cao** ở cuối các trang
chức năng mở cùng trình duyệt với nhóm tương ứng.

Không có máy thật, chọn **Tra cứu QEMU không cần root** để tìm trong 17.779
đường dẫn trên DoraCore 6.6.166-rc1 ARM64 với 2 vCPU. Bộ lọc **Có bit ghi**
lọc theo bit quyền trong lần quét đó. **Có trình chỉnh** chỉ giữ các mục có
quy tắc đã quét được hoặc trang điều chỉnh tương ứng. Bộ lọc giữ lại 2.381
mục trong ảnh chụp QEMU. Trong số này có 128 liên kết BDI và 84 liên kết đến
trình chỉnh ARP hoặc NDP theo mili giây hay byte. Nhấn **Tất cả nhóm** để xem số kết quả của
từng nhóm theo từ khóa đang tìm. Chọn nhóm khác để giữ nguyên truy vấn.
Dữ liệu QEMU chỉ dùng để tra cứu. Chọn
**Đổi mục** để chuyển sang module đã build, Kconfig hoặc khai báo mã nguồn.

Chọn **/sys → Lệnh SLUB** trên máy đã cấp root để thu hồi slab trống hoặc
kiểm tra một cache. Mỗi lệnh cần xác nhận riêng. Kernel có thể từ chối
kiểm tra nếu cache chưa bật gỡ lỗi. Trên QEMU có 546 đường dẫn lệnh thuộc
273 cache. **Chưa hỗ trợ** lọc 3.180 tệp có bit đọc và ghi nhưng chưa có
trình chỉnh hay thao tác tương ứng. Chọn **Tất cả nhóm** để lọc theo
loại tệp. Số bên cạnh mỗi nhóm được tính theo từ khóa tìm kiếm hiện tại.
Chạm vào một đường dẫn để xem quyền và lý do app chỉ hiển thị thông tin.

**Nguồn điện.** Tìm `power/wakeup` để xem thiết bị có thể đánh thức máy.
Tìm `pmdown_time` để chỉnh độ trễ tắt nguồn âm thanh sau khi dừng phát.
Tìm `workqueue` rồi chọn `cpumask` để chọn CPU cho từng hàng đợi.
Các thiết lập này cần root và xác nhận trước khi ghi.

**Cấu hình mạng.** Tìm IGMP, MLD, ARP hoặc NDP. Với các mục kết hợp
cấu hình chung và riêng, kiểm tra cả dòng `conf/all` và lựa chọn của
giao diện trước khi nhấn Áp dụng. Tên `default` chỉ cấu hình mặc định.

**Phân tải mạng.** Tìm RPS hoặc XPS trong Tinh chỉnh. Chọn đúng giao diện
và hàng đợi, sau đó chạm vào CPU hoặc hàng đợi nhận để tạo mặt nạ.
Kiểm tra giá trị hiện tại và giá trị mới trước khi xác nhận. Bỏ chọn
tất cả để xóa ánh xạ. RFS có hai bảng riêng cho hệ thống và hàng đợi nhận.

**Lịch I/O.** Tìm `/queue/scheduler` rồi chọn đúng ổ. App liệt kê các lựa
chọn được hỗ trợ trên ổ và quét lại sau khi đổi. Các thông số BFQ, ADIOS,
Kyber và mq-deadline phụ thuộc vào bộ lập lịch đang chạy.

**Ổ lưu trữ.** Chọn Tinh chỉnh rồi tìm `/sys/block/sdb/queue` để chỉ chỉnh
ổ sdb, hoặc đổi tên ổ theo thiết bị đang dùng. Mỗi dòng hiển thị đường dẫn
bí danh và đường dẫn thiết bị. Nếu bí danh trỏ đến vị trí khác, app yêu cầu
quét lại. Mục lưu trữ ở trang Hệ thống vẫn áp dụng chung cho các ổ `sd*`
và cần xác nhận riêng.

Nhấn biểu tượng tải xuống cạnh số kết quả để lưu danh sách đã lọc thành JSON.
File ghi rõ nguồn, số dòng và tình trạng quét. Với sysfs và sysctl, file chỉ
chứa đường dẫn, quyền và bí danh đã đối chiếu nếu có. Chọn nơi lưu bằng trình chọn tệp Android. Khi chia sẻ,
hãy kiểm tra tên đường dẫn có chứa thông tin thiết bị hay không.

- **Chưa kết nối** có thể xem [quy tắc chỉnh](inventory-controls.md),
  cấu hình mayfly và module đã build, cùng [chỉ mục mã nguồn](inventory/README.md).
  Mục **Khai báo** ghi phiên bản mã nguồn riêng. Cấu hình và module
  mang phiên bản bản dựng mayfly. Hai phiên bản có thể khác nhau.
- **Đã kết nối** có thể quét các file trên sysfs, sysctl, thư mục proc của
  hãng, module đang nạp và cấu hình kernel hiện tại nếu có. Nhấn nút làm mới
  để quét lại sau khi đổi governor hoặc nạp module. Cờ ghi là quyền của file.
  Một driver vẫn có thể từ chối yêu cầu ghi. Với `autosuspend_delay_ms`,
  chọn **/sys → Tự ngủ → Kiểm tra** để kiểm tra riêng độ trễ của các
  thiết bị. Các giá trị đọc được trong khoảng −1 đến 60.000 ms có
  trình chỉnh. Chọn **Tất cả** để xem mục không đọc được, ngoài giới
  hạn hoặc chưa kiểm tra. Sau khi quét lại /sys, cần kiểm tra lại.
  Kết quả không được lưu trong tệp JSON.
- **Tinh chỉnh** liệt kê các đường dẫn có quy tắc. Chạm một mục để đọc giá trị.
  Bộ đệm TCP dùng ba trường theo thứ tự tối thiểu, mặc định và tối đa.
  UKSM dùng bốn trường cho các cấp đánh giá và tỷ lệ CPU. Mỗi lần xác nhận
  sẽ gửi toàn bộ các trường cùng nhau. App kiểm tra lại giá trị cũ trước
  khi ghi và đọc lại kết quả.
  Một dịch vụ khác vẫn có thể thay đổi giá trị giữa hai lần đọc. Những thay
  đổi nâng cao không được module Boot lưu lại. Các thiết lập của màn hình
  chính vẫn dùng cơ chế lưu cấu hình Toolkit.
- **Giới hạn** của mỗi lần quét là 250.000 dòng hoặc 32 MiB. App báo khi
  kết quả bị cắt. Trình quét không đi theo liên kết thư mục, không duyệt
  debugfs, tracefs hoặc BPF và không đọc hàng loạt giá trị của thiết bị.
  File thiếu quy tắc chỉ hiện thông tin. Các giao diện ioctl, netlink và
  hành động một lần không phải công tắc sysfs.

## BORE và SCX

Kernel mặc định dùng BORE. Muốn dùng SCX, chọn một chế độ rồi nhấn **Áp dụng**.
Vtime chia thời gian theo trọng số, FIFO xếp theo thứ tự đến, còn **Partial**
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

Bản này đã được thử với Flutter 3.47.1, Dart 3.13.1, Android SDK 36 và
Gradle Wrapper 9.3.1. Chạy các lệnh từ thư mục `tools/sched_ext/android`.

```sh
flutter pub get
flutter analyze
flutter test
flutter build apk --debug --target-platform android-arm64
flutter build apk --release --target-platform android-arm64
```

Ký tệp `build/app/outputs/apk/release/app-release-unsigned.apk` bằng khóa
riêng trước khi cài. Gói Boot nằm ở
`build/app/generated/bootAssets/DoraCore-Toolkit-Boot.zip` và trong APK.
Xem [bộ thử QEMU](tests/README.md) để chạy bộ điều khiển từ APK đã ký
trên kernel ARM64. Thư mục `test/` chứa các bài thử Flutter về căn lề, bố cục,
quyền root, luồng cập nhật và điều khiển SCX.

Gradle kiểm tra SHA-256 của `prebuilts/arm64-v8a/scx_simple` rồi đóng gói
thành `lib/arm64-v8a/libscx_simple.so`. Mã nguồn loader và BPF nằm trong
[tools/sched_ext](../) ở commit `dbd4cbb5081e`. Lệnh biên dịch được ghi trong
[android/app/build.gradle](android/app/build.gradle). Để dùng loader tĩnh ARM64 tự build với
BTF của kernel đích, chạy lệnh sau.

```sh
ORG_GRADLE_PROJECT_scxLoader=/path/to/scx_simple flutter build apk --debug --target-platform android-arm64
```

## Nguồn

Giao diện Flutter dùng Exo 2 và Tomorrow theo giấy phép SIL Open Font License
trong `assets/fonts/`, biểu tượng Lucide và hình rồng tạo riêng cho ứng dụng.
Mã Android trong `android/app/src/main/java` xử lý lệnh root, xuất ZIP và đọc
thông tin thiết bị qua kênh `dev.doracore.scx/control`.
Nội dung trợ giúp và chuỗi dịch xuất phát từ `webroot/app.js`. Phần điều khiển
và khởi động được điều chỉnh từ `dc.sh`, `post-fs-data.sh` và `service.sh`
tại commit `a0e403f708414f3c1fb8d4562bdc3384d5d148c1` của dự án trên.
