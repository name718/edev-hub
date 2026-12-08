#ifndef EDEV_LOG_H
#define EDEV_LOG_H

typedef enum {
    EDEV_LOG_DEBUG = 0,
    EDEV_LOG_INFO  = 1,
    EDEV_LOG_WARN  = 2,
    EDEV_LOG_ERROR = 3,
} edev_log_level_t;

/**
 * @brief 打开日志文件并初始化双缓冲，原有文件内容会保留。
 * @return EDEV_OK 成功，EDEV_ERR_INVAL 参数无效或已初始化，EDEV_ERR_IO 打开失败。
 */
int edev_log_init(const char *file_path, edev_log_level_t level);

/** @brief 设置最低记录级别，无效级别会被忽略。 */
void edev_log_set_level(edev_log_level_t level);
edev_log_level_t edev_log_get_level(void);

/** @brief 格式化一行日志并尝试入缓冲。缓冲无法容纳时丢弃该行并计数。 */
void edev_log_write(edev_log_level_t level, const char *file, int line,
                    const char *fmt, ...) __attribute__((format(printf, 4, 5)));

/** @brief 关闭日志文件。Day 6 只缓存日志，未落盘的内容会随关闭丢弃。 */
void edev_log_shutdown(void);

/* 可变参数包含格式串本身，因此仅传格式串时也符合 C11。 */
#define LOG_DEBUG(...) edev_log_write(EDEV_LOG_DEBUG, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_INFO(...)  edev_log_write(EDEV_LOG_INFO,  __FILE__, __LINE__, __VA_ARGS__)
#define LOG_WARN(...)  edev_log_write(EDEV_LOG_WARN,  __FILE__, __LINE__, __VA_ARGS__)
#define LOG_ERROR(...) edev_log_write(EDEV_LOG_ERROR, __FILE__, __LINE__, __VA_ARGS__)

#endif /* EDEV_LOG_H */
