/*
 * NativeBridgeMetalMore.inc -- metal50 (24 December 2026): the calls of Metal that 3D programs make and the frontend had none for.
 *
 * The 3D test (tools/metal2/mtltest3d.m) on the phone, round 92: a multisampled pass was never resolved, a draw whose counts lie in a
 * buffer raised an exception, and a function with an argument buffer had no encoder. Here, over the bridge's NativeMetalMore.rs:
 * argument encoders and the resources they name, indirect draws and dispatches, arrays of viewports, scissors and samplers, the depth
 * clip mode, tessellation, store actions said late, swizzled views, a pipeline's reflection, functions' constants and attributes,
 * Metal source compiled by the system's own compiler, passes encoded in parts by several threads, and the device's sizes.
 *
 * Included by NativeBridgeMetalFrontend.mm after its classes (categories of them; the two compile as one file). The reflection classes, the
 * patch draws, the compiler's request and the copies by slices and levels are AdrenoMetal's (github.com/UniXNU/AdrenoMetal c9ebd2f,
 * 18 November 2026, MIT); the rest is ours.
 */

// A line for a call this driver has nothing for, once a call: what a program that draws wrongly asked.
static void unanswered(const char *what) {
 static std::mutex lock;static std::vector<const char *> told;
 std::lock_guard<std::mutex> guard(lock);
 if(told.size()>=64 || std::find(told.begin(),told.end(),what)!=told.end())return;
 told.push_back(what);
 NBLOG(@"native-metal: %s: not supported",what);
}

// ---- pipeline reflection ----
// The `reflection:` of a pipeline's creation, from the runtime's JSON (nmb_*_pipeline_reflection): subclasses of Metal's own reflection
// classes (MTLArgument, which also answers MTLBinding's selectors, MTLStructType, MTLStructMember, MTLArrayType, MTLPointerType,
// MTLTextureReferenceType and the pipeline reflections), so a caller's class checks pass and a getter not answered here is the base
// class's. An engine that reads every uniform's offset and every texture's index from it draws zeros without it.
@class NBStructType,NBArrayType,NBPointerType,NBTextureReferenceType;
static NSUInteger reflectionValue(NSDictionary *json,NSString *key) {return [json[key] unsignedIntegerValue];}
static NBStructType *reflectionStruct(NSDictionary *json);
static NBArrayType *reflectionArray(NSDictionary *json);
static NBPointerType *reflectionPointer(NSDictionary *json);
static NBTextureReferenceType *reflectionTexture(NSDictionary *json);
@interface NBTextureReferenceType : MTLTextureReferenceType
@property(nonatomic,strong) NSDictionary *json;
@end
@implementation NBTextureReferenceType
- (MTLDataType)dataType {return MTLDataTypeTexture;}
- (MTLDataType)textureDataType {return (MTLDataType)reflectionValue(_json,@"dataType");}
- (MTLTextureType)textureType {return (MTLTextureType)reflectionValue(_json,@"textureType");}
- (MTLBindingAccess)access {return (MTLBindingAccess)reflectionValue(_json,@"access");}
- (BOOL)isDepthTexture {return [_json[@"depth"] boolValue];}
@end
@interface NBPointerType : MTLPointerType
@property(nonatomic,strong) NSDictionary *json;
@end
@implementation NBPointerType
- (MTLDataType)dataType {return MTLDataTypePointer;}
- (MTLDataType)elementType {return (MTLDataType)reflectionValue(_json,@"elementType");}
- (MTLBindingAccess)access {return (MTLBindingAccess)reflectionValue(_json,@"access");}
- (NSUInteger)alignment {return reflectionValue(_json,@"alignment");}
- (NSUInteger)dataSize {return reflectionValue(_json,@"size");}
- (BOOL)elementIsArgumentBuffer {return [_json[@"argumentBuffer"] boolValue];}
- (MTLStructType *)elementStructType {return (MTLStructType *)reflectionStruct(_json[@"struct"]);}
- (MTLArrayType *)elementArrayType {return (MTLArrayType *)reflectionArray(_json[@"array"]);}
@end
@interface NBArrayType : MTLArrayType
@property(nonatomic,strong) NSDictionary *json;
@end
@implementation NBArrayType
- (MTLDataType)dataType {return MTLDataTypeArray;}
- (MTLDataType)elementType {return (MTLDataType)reflectionValue(_json,@"elementType");}
- (NSUInteger)arrayLength {return reflectionValue(_json,@"length");}
- (NSUInteger)stride {return reflectionValue(_json,@"stride");}
- (NSUInteger)argumentIndexStride {return reflectionValue(_json,@"argumentIndexStride");}
- (MTLStructType *)elementStructType {return (MTLStructType *)reflectionStruct(_json[@"struct"]);}
- (MTLArrayType *)elementArrayType {return (MTLArrayType *)reflectionArray(_json[@"array"]);}
- (MTLPointerType *)elementPointerType {return (MTLPointerType *)reflectionPointer(_json[@"pointer"]);}
- (MTLTextureReferenceType *)elementTextureReferenceType {return (MTLTextureReferenceType *)reflectionTexture(_json[@"texture"]);}
@end
@interface NBStructMember : MTLStructMember
@property(nonatomic,strong) NSDictionary *json;
@end
@implementation NBStructMember
- (NSString *)name {return _json[@"name"];}
- (NSUInteger)offset {return reflectionValue(_json,@"offset");}
- (MTLDataType)dataType {return (MTLDataType)reflectionValue(_json,@"dataType");}
- (NSUInteger)argumentIndex {return reflectionValue(_json,@"argumentIndex");}
- (MTLStructType *)structType {return (MTLStructType *)reflectionStruct(_json[@"struct"]);}
- (MTLArrayType *)arrayType {return (MTLArrayType *)reflectionArray(_json[@"array"]);}
- (MTLPointerType *)pointerType {return (MTLPointerType *)reflectionPointer(_json[@"pointer"]);}
- (MTLTextureReferenceType *)textureReferenceType {return (MTLTextureReferenceType *)reflectionTexture(_json[@"texture"]);}
@end
@interface NBStructType : MTLStructType
@property(nonatomic,strong) NSArray *memberList;
@end
@implementation NBStructType
- (MTLDataType)dataType {return MTLDataTypeStruct;}
- (NSArray<MTLStructMember *> *)members {return _memberList;}
- (MTLStructMember *)memberByName:(NSString *)name {
 for(NBStructMember *member in _memberList)if([member.name isEqualToString:name])return member;
 return nil;
}
@end
static NBStructType *reflectionStruct(NSDictionary *json) {
 if(![json isKindOfClass:[NSDictionary class]])return nil;
 NSMutableArray *members=[NSMutableArray array];
 for(NSDictionary *m in json[@"members"]){NBStructMember *member=[NBStructMember new];member.json=m;[members addObject:member];}
 NBStructType *type=[NBStructType new];type.memberList=members;return type;
}
static NBArrayType *reflectionArray(NSDictionary *json) {
 if(![json isKindOfClass:[NSDictionary class]])return nil;
 NBArrayType *type=[NBArrayType new];type.json=json;return type;
}
static NBPointerType *reflectionPointer(NSDictionary *json) {
 if(![json isKindOfClass:[NSDictionary class]])return nil;
 NBPointerType *type=[NBPointerType new];type.json=json;return type;
}
static NBTextureReferenceType *reflectionTexture(NSDictionary *json) {
 if(![json isKindOfClass:[NSDictionary class]])return nil;
 NBTextureReferenceType *type=[NBTextureReferenceType new];type.json=json;return type;
}
// One argument: MTLArgument's getters, and MTLBinding's (with MTLBufferBinding's, MTLTextureBinding's and MTLThreadgroupBinding's),
// whose `type` values are MTLArgumentType's.
@interface NBArgument : MTLArgument
@property(nonatomic,strong) NSDictionary *json;
@property(nonatomic,strong) NBStructType *madeStruct;   // made once: callers walk its members by identity
@end
@implementation NBArgument
- (NSString *)name {return _json[@"name"];}
- (MTLArgumentType)type {return (MTLArgumentType)reflectionValue(_json,@"type");}
- (MTLBindingAccess)access {return (MTLBindingAccess)reflectionValue(_json,@"access");}
- (NSUInteger)index {return reflectionValue(_json,@"index");}
- (BOOL)isActive {return [_json[@"used"] boolValue];}
- (BOOL)isUsed {return self.isActive;}
- (BOOL)isArgument {return [_json[@"argument"] boolValue];}
- (NSUInteger)bufferAlignment {return reflectionValue(_json[@"buffer"],@"alignment");}
- (NSUInteger)bufferDataSize {return reflectionValue(_json[@"buffer"],@"size");}
- (MTLDataType)bufferDataType {return (MTLDataType)reflectionValue(_json[@"buffer"],@"dataType");}
- (MTLStructType *)bufferStructType {
 if(!_madeStruct)_madeStruct=reflectionStruct(_json[@"buffer"][@"struct"]);
 return _madeStruct;
}
- (MTLPointerType *)bufferPointerType {return (MTLPointerType *)reflectionPointer(_json[@"buffer"][@"pointer"]);}
- (NSUInteger)threadgroupMemoryAlignment {return reflectionValue(_json[@"threadgroup"],@"alignment");}
- (NSUInteger)threadgroupMemoryDataSize {return reflectionValue(_json[@"threadgroup"],@"size");}
- (MTLTextureType)textureType {return (MTLTextureType)reflectionValue(_json[@"texture"],@"textureType");}
- (MTLDataType)textureDataType {return (MTLDataType)reflectionValue(_json[@"texture"],@"dataType");}
- (BOOL)isDepthTexture {return [_json[@"texture"][@"depth"] boolValue];}
- (NSUInteger)arrayLength {return _json[@"texture"]?reflectionValue(_json[@"texture"],@"arrayLength"):1;}
- (NSString *)description {return [NSString stringWithFormat:@"<NBArgument %@ type %lu index %lu>",self.name,(unsigned long)self.type,(unsigned long)self.index];}
@end
@interface NBRenderPipelineReflection : MTLRenderPipelineReflection
@property(nonatomic,strong) NSArray *vertexList,*fragmentList;
@end
@implementation NBRenderPipelineReflection
- (NSArray *)vertexArguments {return _vertexList;}
- (NSArray *)fragmentArguments {return _fragmentList;}
- (NSArray *)tileArguments {return @[];}
- (NSArray *)vertexBindings {return _vertexList;}
- (NSArray *)fragmentBindings {return _fragmentList;}
- (NSArray *)tileBindings {return @[];}
- (NSArray *)objectBindings {return @[];}
- (NSArray *)meshBindings {return @[];}
@end
@interface NBComputePipelineReflection : MTLComputePipelineReflection
@property(nonatomic,strong) NSArray *argumentList;
@end
@implementation NBComputePipelineReflection
- (NSArray *)arguments {return _argumentList;}
- (NSArray *)bindings {return _argumentList;}
@end
// The runtime's JSON as objects (nil, with the reason logged, for a refusal).
static NSDictionary *reflectionJSON(NmbReflection *reflection,const char *what) {
 if(!reflection){NBLOG(@"native-metal: %s reflection refused: %@",what,lastError());return nil;}
 const char *text=nmb_reflection_json(reflection);
 NSData *data=text?[NSData dataWithBytes:text length:strlen(text)]:nil;
 NSDictionary *json=data?[NSJSONSerialization JSONObjectWithData:data options:0 error:nil]:nil;
 nmb_reflection_release(reflection);
 if(![json isKindOfClass:[NSDictionary class]]){NBLOG(@"native-metal: %s reflection is not JSON",what);return nil;}
 return json;
}
static NSArray *reflectionArguments(NSArray *bindings) {
 NSMutableArray *arguments=[NSMutableArray array];
 for(NSDictionary *b in bindings)if([b isKindOfClass:[NSDictionary class]]){NBArgument *argument=[NBArgument new];argument.json=b;[arguments addObject:argument];}
 return arguments;
}
static id renderReflection(const NmbRenderPipelineDescriptor *p) {
 NSDictionary *json=reflectionJSON(nmb_render_pipeline_reflection(p),"render pipeline");
 if(!json)return nil;
 NBRenderPipelineReflection *reflection=[NBRenderPipelineReflection new];
 reflection.vertexList=reflectionArguments(json[@"vertex"]);reflection.fragmentList=reflectionArguments(json[@"fragment"]);
 return reflection;
}
static id computeReflection(const NmbComputePipelineDescriptor *p) {
 NSDictionary *json=reflectionJSON(nmb_compute_pipeline_reflection(p),"compute pipeline");
 if(!json)return nil;
 NBComputePipelineReflection *reflection=[NBComputePipelineReflection new];reflection.argumentList=reflectionArguments(json[@"bindings"]);
 return reflection;
}


// ---- argument encoders ----
// What writes the resources of an argument buffer into the caller's buffer, where its function reads them. A program names the resources
// it reaches so with useResource: or useHeap: (below), as Metal asks.
@interface NBArgumentEncoder : NBObject
@property(nonatomic) NmbArgumentEncoder *handle;
@property(nonatomic,strong) NBBuffer *target;
@end
@implementation NBArgumentEncoder
- (void)dealloc {nmb_argument_encoder_release(_handle);}
- (void)check:(bool)ok what:(const char *)what {
 static std::atomic<int> told{0};
 if(!ok && told++<32)NBLOG(@"native-metal: argument encoder: %s: %@",what,lastError());
}
- (NSUInteger)encodedLength {uint64_t l[2]={};return nmb_argument_encoder_layout(_handle,l)?(NSUInteger)l[0]:0;}
- (NSUInteger)alignment {uint64_t l[2]={};return nmb_argument_encoder_layout(_handle,l)?(NSUInteger)l[1]:0;}
- (void)setArgumentBuffer:(id<MTLBuffer>)b startOffset:(NSUInteger)o arrayElement:(NSUInteger)element {
 if(b && ![(id)b isKindOfClass:[NBBuffer class]]){unanswered("setArgumentBuffer: of another driver's buffer");return;}
 _target=(NBBuffer *)b;
 [self check:nmb_argument_encoder_set_target(_handle,b?[(NBBuffer *)b handle]:nullptr,o,element) what:"setArgumentBuffer"];
}
- (void)setArgumentBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o {[self setArgumentBuffer:b startOffset:o arrayElement:0];}
- (void)setBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o atIndex:(NSUInteger)i {
 if(b && ![(id)b isKindOfClass:[NBBuffer class]]){unanswered("an argument buffer's buffer of another driver");return;}
 [self check:nmb_argument_encoder_set_buffer(_handle,b?[(NBBuffer *)b handle]:nullptr,o,(uint32_t)i) what:"setBuffer"];
}
- (void)setBuffers:(const id<MTLBuffer> __unsafe_unretained [])b offsets:(const NSUInteger [])o withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self setBuffer:b[k] offset:o[k] atIndex:r.location+k];
}
- (void)setTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i {
 if(t && ![(id)t isKindOfClass:[NBTexture class]]){unanswered("an argument buffer's texture of another driver");return;}
 [self check:nmb_argument_encoder_set_texture(_handle,t?[(NBTexture *)t handle]:nullptr,(uint32_t)i) what:"setTexture"];
}
- (void)setTextures:(const id<MTLTexture> __unsafe_unretained [])t withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self setTexture:t[k] atIndex:r.location+k];
}
- (void)setSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i {
 if(s && ![(id)s isKindOfClass:[NBSampler class]]){unanswered("an argument buffer's sampler of another driver");return;}
 [self check:nmb_argument_encoder_set_sampler(_handle,s?[(NBSampler *)s handle]:nullptr,(uint32_t)i) what:"setSamplerState"];
}
- (void)setSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self setSamplerState:s[k] atIndex:r.location+k];
}
- (void *)constantDataAtIndex:(NSUInteger)i {
 void *data=nmb_argument_encoder_constant_data(_handle,(uint32_t)i);
 [self check:data!=nullptr what:"constantDataAtIndex"];return data;
}
- (id<MTLArgumentEncoder>)newArgumentEncoderForBufferAtIndex:(NSUInteger)i {
 NmbArgumentEncoder *handle=nmb_argument_encoder_nested(_handle,(uint32_t)i);
 if(!handle){[self check:false what:"newArgumentEncoderForBufferAtIndex"];return nil;}
 NBArgumentEncoder *encoder=[NBArgumentEncoder new];encoder.handle=handle;return (id<MTLArgumentEncoder>)encoder;
}
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)p atIndex:(NSUInteger)i {(void)p;(void)i;unanswered("a render pipeline in an argument buffer");}
- (void)setRenderPipelineStates:(const id<MTLRenderPipelineState> __unsafe_unretained [])p withRange:(NSRange)r {(void)p;(void)r;unanswered("a render pipeline in an argument buffer");}
- (void)setComputePipelineState:(id<MTLComputePipelineState>)p atIndex:(NSUInteger)i {(void)p;(void)i;unanswered("a compute pipeline in an argument buffer");}
- (void)setComputePipelineStates:(const id<MTLComputePipelineState> __unsafe_unretained [])p withRange:(NSRange)r {(void)p;(void)r;unanswered("a compute pipeline in an argument buffer");}
- (void)setIndirectCommandBuffer:(id<MTLIndirectCommandBuffer>)c atIndex:(NSUInteger)i {(void)c;(void)i;unanswered("an indirect command buffer in an argument buffer");}
- (void)setIndirectCommandBuffers:(const id<MTLIndirectCommandBuffer> __unsafe_unretained [])c withRange:(NSRange)r {(void)c;(void)r;unanswered("an indirect command buffer in an argument buffer");}
@end
static id<MTLArgumentEncoder> argumentEncoder(NmbArgumentEncoder *handle,const char *what) {
 if(!handle){NBLOG(@"native-metal: %s refused: %@",what,lastError());return nil;}
 NBArgumentEncoder *encoder=[NBArgumentEncoder new];encoder.handle=handle;return (id<MTLArgumentEncoder>)encoder;
}
static id<MTLArgumentEncoder> argumentEncoderOf(const std::vector<NmbArgumentDescriptor> &arguments,const char *what) {
 return argumentEncoder(nmb_argument_encoder_new_with(gDevice,arguments.data(),arguments.size()),what);
}

// ---- functions ----
@interface NBFunctionConstant : NSObject
@property(nonatomic,copy) NSString *name;
@property(nonatomic) MTLDataType type;
@property(nonatomic) NSUInteger index;
@property(nonatomic,getter=isRequired) BOOL required;
@end
@implementation NBFunctionConstant
@end
// An MTLAttribute or an MTLVertexAttribute (one set of getters for the two).
@interface NBFunctionAttribute : NSObject
@property(nonatomic,copy) NSString *name;
@property(nonatomic) NSUInteger attributeIndex;
@property(nonatomic) MTLDataType attributeType;
@property(nonatomic,getter=isActive) BOOL active;
@property(nonatomic,getter=isPatchData) BOOL patchData;
@property(nonatomic,getter=isPatchControlPointData) BOOL patchControlPointData;
@end
@implementation NBFunctionAttribute
@end
@implementation NBFunction (Metal3D)
- (MTLPatchType)patchType {return (MTLPatchType)nmb_function_patch_type(self.handle);}
- (NSInteger)patchControlPointCount {return (NSInteger)nmb_function_patch_control_point_count(self.handle);}
- (NSArray *)stageInputAttributes {
 const int32_t count=nmb_function_attribute_count(self.handle);
 NSMutableArray *attributes=[NSMutableArray array];
 for(int32_t i=0;i<count;i++) {
  char name[1024];uint64_t facts[5]={};
  const size_t length=nmb_function_attribute_at(self.handle,(uint32_t)i,name,sizeof name,facts);
  if(!length || length>sizeof name)continue;
  NBFunctionAttribute *a=[NBFunctionAttribute new];a.name=@(name);a.attributeIndex=facts[0];a.attributeType=(MTLDataType)facts[1];
  a.active=facts[2]!=0;a.patchData=facts[3]!=0;a.patchControlPointData=facts[4]!=0;[attributes addObject:a];
 }
 return attributes;
}
- (NSArray *)vertexAttributes {return self.functionType==MTLFunctionTypeVertex?[self stageInputAttributes]:@[];}
- (NSDictionary *)functionConstantsDictionary {
 NSMutableDictionary *result=[NSMutableDictionary dictionary];
 for(uint32_t i=0,n=nmb_function_constant_count(self.handle);i<n;i++) {
  const size_t size=nmb_function_constant_name_size(self.handle,i);if(!size)continue;
  std::vector<char> name(size);uint64_t index=0,type=0;bool required=false;
  if(!nmb_function_constant_at(self.handle,i,name.data(),name.size(),&index,&type,&required))continue;
  NBFunctionConstant *c=[NBFunctionConstant new];c.name=@(name.data());c.index=index;c.type=(MTLDataType)type;c.required=required;
  result[c.name]=c;
 }
 return result;
}
- (id<MTLArgumentEncoder>)newArgumentEncoderWithBufferIndex:(NSUInteger)index {
 return argumentEncoder(nmb_argument_encoder_new(self.handle,(uint32_t)index),"newArgumentEncoderWithBufferIndex");
}
- (id<MTLArgumentEncoder>)newArgumentEncoderWithBufferIndex:(NSUInteger)index reflection:(MTLAutoreleasedArgument *)reflection {
 if(reflection)*reflection=nil;
 return [self newArgumentEncoderWithBufferIndex:index];
}
@end

// ---- textures, buffers, samplers ----
@implementation NBTexture (Metal3D)
- (NSUInteger)allocatedSize {return (NSUInteger)nmb_texture_allocated_size(gDevice,self.handle);}
- (MTLHazardTrackingMode)hazardTrackingMode {return (MTLHazardTrackingMode)((self.descriptor.options&MTLResourceHazardTrackingModeMask)>>MTLResourceHazardTrackingModeShift);}
- (BOOL)isAliasable {return nmb_resource_is_aliasable(nullptr,self.handle);}
- (void)makeAliasable {if(!nmb_resource_make_aliasable(nullptr,self.handle))NBLOG(@"native-metal: texture makeAliasable: %@",lastError());}
- (BOOL)allowGPUOptimizedContents {return YES;}
- (MTLTextureCompressionType)compressionType {return MTLTextureCompressionTypeLossless;}
- (NSUInteger)firstMipmapInTail {return self.descriptor.levels;}
- (NSUInteger)tailSizeInBytes {return 0;}
- (BOOL)isSparse {return NO;}
- (BOOL)isShareable {return NO;}
- (MTLSharedTextureHandle *)newSharedTextureHandle {return nil;}
- (NSUInteger)parentRelativeLevel {return 0;}
- (NSUInteger)parentRelativeSlice {return 0;}
- (MTLTextureSwizzleChannels)swizzle {
 const uint64_t s=self.descriptor.swizzle;
 if(!s)return MTLTextureSwizzleChannelsDefault;
 return MTLTextureSwizzleChannelsMake((MTLTextureSwizzle)(s&255),(MTLTextureSwizzle)((s>>8)&255),(MTLTextureSwizzle)((s>>16)&255),(MTLTextureSwizzle)((s>>24)&255));
}
- (MTLResourceID)gpuResourceID {return MTLResourceID{nmb_texture_gpu_resource_id(self.handle)};}
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)format textureType:(MTLTextureType)type levels:(NSRange)levels slices:(NSRange)slices
                                        swizzle:(MTLTextureSwizzleChannels)swizzle {
 const uint64_t packed=packedSwizzle(swizzle);
 if(!packed)return [self newTextureViewWithPixelFormat:format textureType:type levels:levels slices:slices];
 const uint64_t l[2]={levels.location,levels.length},s[2]={slices.location,slices.length};
 if(!self.surface && !self.buffer)format=dexr(format);
 return [self view:nmb_texture_new_view_swizzle(self.handle,format,type,l,s,packed)];
}
@end
@implementation NBBuffer (Metal3D)
- (BOOL)isAliasable {return nmb_resource_is_aliasable(self.handle,nullptr);}
- (void)makeAliasable {if(!nmb_resource_make_aliasable(self.handle,nullptr))NBLOG(@"native-metal: buffer makeAliasable: %@",lastError());}
- (void)addDebugMarker:(NSString *)marker range:(NSRange)range {(void)marker;(void)range;}
- (void)removeAllDebugMarkers {}
@end
@implementation NBSampler (Metal3D)
- (MTLResourceID)gpuResourceID {return MTLResourceID{nmb_sampler_gpu_resource_id(self.handle)};}
@end

// ---- encoders ----
@implementation NBEncoder (Metal3D)
// A resource an argument buffer names: the runtime puts it in the command buffer's order, and it is held until the work is done. A refusal
// is told, not fatal: the caller names what it may use, more than the draws read.
- (void)use:(id<MTLResource>)r usage:(uint64_t)usage stages:(uint64_t)stages {
 NBBuffer *buffer=[(id)r isKindOfClass:[NBBuffer class]]?(NBBuffer *)r:nil;
 NBTexture *texture=!buffer && [(id)r isKindOfClass:[NBTexture class]]?(NBTexture *)r:nil;
 if(!buffer && !texture)return;
 NBCommandBuffer *commandBuffer=self.commandBuffer;own(commandBuffer,r);
 if(usage&MTLResourceUsageWrite)writes(commandBuffer,buffer);
 if(texture.surface){[commandBuffer.surfaces addObject:texture];if(usage&MTLResourceUsageWrite)[commandBuffer->writtenSurfaces addObject:texture];}
 static std::atomic<int> told{0};
 if(!nmb_encoder_use_resource(self.handle,buffer?buffer.handle:nullptr,texture?texture.handle:nullptr,usage&(MTLResourceUsageRead|MTLResourceUsageWrite|4),stages) && told++<16)
  NBLOG(@"native-metal: useResource: %@",lastError());
}
- (void)heap:(id<MTLHeap>)h stages:(uint64_t)stages {
 if(![(id)h isKindOfClass:[NBHeap class]])return;
 own(self.commandBuffer,h);
 static std::atomic<int> told{0};
 if(!nmb_encoder_use_heap(self.handle,[(NBHeap *)h handle],stages) && told++<16)NBLOG(@"native-metal: useHeap: %@",lastError());
}
- (void)barrierAfterQueueStages:(NSUInteger)a beforeStages:(NSUInteger)b {(void)a;(void)b;}
// The runtime orders the commands of an encoder by what they read and write.
- (void)memoryBarrierWithResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n {(void)r;(void)n;}
- (void)sampleCountersInBuffer:(id)buffer atSampleIndex:(NSUInteger)index withBarrier:(BOOL)barrier {(void)buffer;(void)index;(void)barrier;}
- (void)executeCommandsInBuffer:(id)commands withRange:(NSRange)range {(void)commands;(void)range;unanswered("executeCommandsInBuffer:withRange:");}
- (void)executeCommandsInBuffer:(id)commands indirectBuffer:(id<MTLBuffer>)b indirectBufferOffset:(NSUInteger)o {
 (void)commands;(void)b;(void)o;unanswered("executeCommandsInBuffer:indirectBuffer:");
}
- (NBBuffer *)indirect:(id<MTLBuffer>)b {
 if(![(id)b isKindOfClass:[NBBuffer class]]){[self.commandBuffer refuse:@"foreign indirect buffer"];return nil;}
 own(self.commandBuffer,b);return (NBBuffer *)b;
}
@end

@implementation NBComputeEncoder (Metal3D)
- (void)setSamplerState:(id<MTLSamplerState>)s lodMinClamp:(float)a lodMaxClamp:(float)b atIndex:(NSUInteger)i {[self sampler:s lodMin:a max:b index:i stage:0];}
- (void)setSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self sampler:s[k] index:r.location+k stage:0];
}
- (void)setSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s lodMinClamps:(const float [])a lodMaxClamps:(const float [])b withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self sampler:s[k] lodMin:a[k] max:b[k] index:r.location+k stage:0];
}
- (void)dispatchThreadgroupsWithIndirectBuffer:(id<MTLBuffer>)b indirectBufferOffset:(NSUInteger)o threadsPerThreadgroup:(MTLSize)group {
 NBBuffer *counts=[self indirect:b];if(!counts)return;
 gDispatches++;self.commandBuffer->encodedWork.dispatches++;
 const uint64_t g[3]={group.width,group.height,group.depth};
 [self check:nmb_compute_dispatch_indirect(self.handle,counts.handle,o,g) what:"dispatchThreadgroupsWithIndirectBuffer"];
}
- (void)setStageInRegion:(MTLRegion)region {(void)region;}   // no pipeline here reads stage inputs (computeDescriptor refuses them)
- (void)setImageblockWidth:(NSUInteger)w height:(NSUInteger)h {(void)w;(void)h;unanswered("setImageblockWidth:height:");}
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u {[self use:r usage:u stages:0];}
- (void)useResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n usage:(MTLResourceUsage)u {
 for(NSUInteger k=0;k<n;k++)[self use:r[k] usage:u stages:0];
}
- (void)useHeap:(id<MTLHeap>)h {[self heap:h stages:0];}
- (void)useHeaps:(const id<MTLHeap> __unsafe_unretained [])h count:(NSUInteger)n {for(NSUInteger k=0;k<n;k++)[self heap:h[k] stages:0];}
@end

@implementation NBRenderEncoder (Metal3D)
- (void)setVertexTextures:(const id<MTLTexture> __unsafe_unretained [])t withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self texture:t[k] index:r.location+k stage:1];
}
- (void)setVertexSamplerState:(id<MTLSamplerState>)s lodMinClamp:(float)a lodMaxClamp:(float)b atIndex:(NSUInteger)i {[self sampler:s lodMin:a max:b index:i stage:1];}
- (void)setFragmentSamplerState:(id<MTLSamplerState>)s lodMinClamp:(float)a lodMaxClamp:(float)b atIndex:(NSUInteger)i {[self sampler:s lodMin:a max:b index:i stage:2];}
- (void)setVertexSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self sampler:s[k] index:r.location+k stage:1];
}
- (void)setFragmentSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self sampler:s[k] index:r.location+k stage:2];
}
- (void)setVertexSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s lodMinClamps:(const float [])a lodMaxClamps:(const float [])b withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self sampler:s[k] lodMin:a[k] max:b[k] index:r.location+k stage:1];
}
- (void)setFragmentSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s lodMinClamps:(const float [])a lodMaxClamps:(const float [])b withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self sampler:s[k] lodMin:a[k] max:b[k] index:r.location+k stage:2];
}
- (void)setViewports:(const MTLViewport *)v count:(NSUInteger)count {
 if(!v || !count || count>16){[self.commandBuffer refuse:@"setViewports: 1 to 16 viewports"];return;}
 double values[16*6];
 for(NSUInteger i=0;i<count;i++){const double one[6]={v[i].originX,v[i].originY,v[i].width,v[i].height,v[i].znear,v[i].zfar};memcpy(values+i*6,one,sizeof one);}
 [self check:nmb_render_set_viewports(self.handle,values,count) what:"setViewports"];
}
- (void)setScissorRects:(const MTLScissorRect *)r count:(NSUInteger)count {
 if(!r || !count || count>16){[self.commandBuffer refuse:@"setScissorRects: 1 to 16 rectangles"];return;}
 uint64_t values[16*4];
 for(NSUInteger i=0;i<count;i++){const uint64_t one[4]={r[i].x,r[i].y,r[i].width,r[i].height};memcpy(values+i*4,one,sizeof one);}
 [self check:nmb_render_set_scissors(self.handle,values,count) what:"setScissorRects"];
}
// A device without depth clamp (Vulkan's depthClamp) clips instead: the draws go on.
- (void)setDepthClipMode:(MTLDepthClipMode)mode {
 static std::atomic<bool> told{false};
 if(!nmb_render_set_depth_clip_mode(self.handle,(uint64_t)mode) && !told.exchange(true))NBLOG(@"native-metal: setDepthClipMode(%lu): %@",(unsigned long)mode,lastError());
}
- (void)setVertexAmplificationCount:(NSUInteger)count viewMappings:(const MTLVertexAmplificationViewMapping *)mappings {
 (void)mappings;if(count>1)[self.commandBuffer refuse:@"vertex amplification is not supported"];
}
- (void)setColorStoreAction:(MTLStoreAction)a atIndex:(NSUInteger)i {
 if(i>7){[self.commandBuffer refuse:@"setColorStoreAction: index past 7"];return;}
 [self check:nmb_render_set_store_action(self.handle,(uint64_t)a,(uint32_t)i) what:"setColorStoreAction"];
}
- (void)setDepthStoreAction:(MTLStoreAction)a {[self check:nmb_render_set_store_action(self.handle,(uint64_t)a,8) what:"setDepthStoreAction"];}
- (void)setStencilStoreAction:(MTLStoreAction)a {[self check:nmb_render_set_store_action(self.handle,(uint64_t)a,9) what:"setStencilStoreAction"];}
- (void)setColorStoreActionOptions:(MTLStoreActionOptions)o atIndex:(NSUInteger)i {(void)o;(void)i;}
- (void)setDepthStoreActionOptions:(MTLStoreActionOptions)o {(void)o;}
- (void)setStencilStoreActionOptions:(MTLStoreActionOptions)o {(void)o;}
- (void)drawPrimitives:(MTLPrimitiveType)t indirectBuffer:(id<MTLBuffer>)b indirectBufferOffset:(NSUInteger)o {
 NBBuffer *counts=[self indirect:b];if(!counts)return;
 gDraws++;self.commandBuffer->encodedWork.draws++;
 [self check:nmb_render_draw_indirect(self.handle,(uint64_t)t,counts.handle,o) what:"drawPrimitives:indirectBuffer:"];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t indexType:(MTLIndexType)k indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o
               indirectBuffer:(id<MTLBuffer>)ib indirectBufferOffset:(NSUInteger)io {
 if(![(id)b isKindOfClass:[NBBuffer class]]){[self.commandBuffer refuse:@"foreign index buffer"];return;}
 NBBuffer *counts=[self indirect:ib];if(!counts)return;
 own(self.commandBuffer,b);
 gDraws++;self.commandBuffer->encodedWork.draws++;
 [self check:nmb_render_draw_indexed_indirect(self.handle,(uint64_t)t,(uint64_t)k,[(NBBuffer *)b handle],o,counts.handle,io) what:"drawIndexedPrimitives:indirectBuffer:"];
}
// ---- tessellation ----
- (bool)patchBuffer:(id<MTLBuffer>)b {
 if(!b)return true;
 if(![(id)b isKindOfClass:[NBBuffer class]]){[self.commandBuffer refuse:@"foreign buffer of a patch draw"];return false;}
 own(self.commandBuffer,b);return true;
}
- (void)setTessellationFactorBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o instanceStride:(NSUInteger)stride {
 if(![self patchBuffer:b])return;
 [self check:nmb_render_set_tessellation_factor_buffer(self.handle,b?[(NBBuffer *)b handle]:nullptr,o,stride) what:"setTessellationFactorBuffer"];
}
- (void)setTessellationFactorScale:(float)scale {[self check:nmb_render_set_tessellation_factor_scale(self.handle,scale) what:"setTessellationFactorScale"];}
- (void)patches:(NSUInteger)points start:(NSUInteger)start count:(NSUInteger)count patchIndex:(id<MTLBuffer>)pi offset:(NSUInteger)po
          points:(id<MTLBuffer>)ci offset:(NSUInteger)co instances:(NSUInteger)instances base:(NSUInteger)base indirect:(id<MTLBuffer>)ib offset:(NSUInteger)io {
 if(![self patchBuffer:pi] || ![self patchBuffer:ci] || ![self patchBuffer:ib])return;
 gDraws++;self.commandBuffer->encodedWork.draws++;
 [self check:nmb_render_draw_patches(self.handle,(uint32_t)points,(uint32_t)start,(uint32_t)count,pi?[(NBBuffer *)pi handle]:nullptr,po,
     ci?[(NBBuffer *)ci handle]:nullptr,co,(uint32_t)instances,(uint32_t)base,ib?[(NBBuffer *)ib handle]:nullptr,io) what:"drawPatches"];
}
- (void)drawPatches:(NSUInteger)n patchStart:(NSUInteger)s patchCount:(NSUInteger)c patchIndexBuffer:(id<MTLBuffer>)pi patchIndexBufferOffset:(NSUInteger)po
      instanceCount:(NSUInteger)i baseInstance:(NSUInteger)b {
 [self patches:n start:s count:c patchIndex:pi offset:po points:nil offset:0 instances:i base:b indirect:nil offset:0];
}
- (void)drawPatches:(NSUInteger)n patchIndexBuffer:(id<MTLBuffer>)pi patchIndexBufferOffset:(NSUInteger)po indirectBuffer:(id<MTLBuffer>)ib
 indirectBufferOffset:(NSUInteger)io {
 if(!ib){[self.commandBuffer refuse:@"nil indirect buffer"];return;}
 [self patches:n start:0 count:0 patchIndex:pi offset:po points:nil offset:0 instances:0 base:0 indirect:ib offset:io];
}
- (void)drawIndexedPatches:(NSUInteger)n patchStart:(NSUInteger)s patchCount:(NSUInteger)c patchIndexBuffer:(id<MTLBuffer>)pi
    patchIndexBufferOffset:(NSUInteger)po controlPointIndexBuffer:(id<MTLBuffer>)ci controlPointIndexBufferOffset:(NSUInteger)co
             instanceCount:(NSUInteger)i baseInstance:(NSUInteger)b {
 if(!ci){[self.commandBuffer refuse:@"nil control point index buffer"];return;}
 [self patches:n start:s count:c patchIndex:pi offset:po points:ci offset:co instances:i base:b indirect:nil offset:0];
}
- (void)drawIndexedPatches:(NSUInteger)n patchIndexBuffer:(id<MTLBuffer>)pi patchIndexBufferOffset:(NSUInteger)po
   controlPointIndexBuffer:(id<MTLBuffer>)ci controlPointIndexBufferOffset:(NSUInteger)co indirectBuffer:(id<MTLBuffer>)ib
      indirectBufferOffset:(NSUInteger)io {
 if(!ci || !ib){[self.commandBuffer refuse:@"nil control point index or indirect buffer"];return;}
 [self patches:n start:0 count:0 patchIndex:pi offset:po points:ci offset:co instances:0 base:0 indirect:ib offset:io];
}
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u {[self use:r usage:u stages:0];}
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u stages:(MTLRenderStages)s {[self use:r usage:u stages:s];}
- (void)useResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n usage:(MTLResourceUsage)u {
 for(NSUInteger k=0;k<n;k++)[self use:r[k] usage:u stages:0];
}
- (void)useResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n usage:(MTLResourceUsage)u stages:(MTLRenderStages)s {
 for(NSUInteger k=0;k<n;k++)[self use:r[k] usage:u stages:s];
}
- (void)useHeap:(id<MTLHeap>)h {[self heap:h stages:0];}
- (void)useHeap:(id<MTLHeap>)h stages:(MTLRenderStages)s {[self heap:h stages:s];}
- (void)useHeaps:(const id<MTLHeap> __unsafe_unretained [])h count:(NSUInteger)n {for(NSUInteger k=0;k<n;k++)[self heap:h[k] stages:0];}
- (void)useHeaps:(const id<MTLHeap> __unsafe_unretained [])h count:(NSUInteger)n stages:(MTLRenderStages)s {for(NSUInteger k=0;k<n;k++)[self heap:h[k] stages:s];}
- (void)memoryBarrierWithScope:(MTLBarrierScope)scope afterStages:(MTLRenderStages)a beforeStages:(MTLRenderStages)b {(void)scope;(void)a;(void)b;}
- (void)memoryBarrierWithResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n afterStages:(MTLRenderStages)a beforeStages:(MTLRenderStages)b {
 (void)r;(void)n;(void)a;(void)b;
}
@end

@implementation NBBlitEncoder (Metal3D)
- (void)copyFromTexture:(id<MTLTexture>)s sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl toTexture:(id<MTLTexture>)d
       destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl sliceCount:(NSUInteger)ns levelCount:(NSUInteger)nl {
 if(sl>s.mipmapLevelCount || nl>s.mipmapLevelCount-sl || dl>d.mipmapLevelCount || nl>d.mipmapLevelCount-dl ||
    ss>sliceCount(s) || ns>sliceCount(s)-ss || ds>sliceCount(d) || ns>sliceCount(d)-ds){[self.commandBuffer refuse:@"texture copy range out of bounds"];return;}
 for(NSUInteger slice=0;slice<ns;slice++)for(NSUInteger level=0;level<nl;level++) {
  const NSUInteger mip=sl+level;
  const MTLSize size=MTLSizeMake(MAX(s.width>>mip,(NSUInteger)1),MAX(s.height>>mip,(NSUInteger)1),MAX(s.depth>>mip,(NSUInteger)1));
  [self copyFromTexture:s sourceSlice:ss+slice sourceLevel:mip sourceOrigin:MTLOriginMake(0,0,0) sourceSize:size
              toTexture:d destinationSlice:ds+slice destinationLevel:dl+level destinationOrigin:MTLOriginMake(0,0,0)];
 }
}
- (void)synchronizeTexture:(id<MTLTexture>)t slice:(NSUInteger)slice level:(NSUInteger)level {(void)t;(void)slice;(void)level;}
// The memory's layout is the runtime's business; what the CPU and the GPU read is the same before and after.
- (void)optimizeContentsForGPUAccess:(id<MTLTexture>)t {(void)t;}
- (void)optimizeContentsForGPUAccess:(id<MTLTexture>)t slice:(NSUInteger)slice level:(NSUInteger)level {(void)t;(void)slice;(void)level;}
- (void)optimizeContentsForCPUAccess:(id<MTLTexture>)t {(void)t;}
- (void)optimizeContentsForCPUAccess:(id<MTLTexture>)t slice:(NSUInteger)slice level:(NSUInteger)level {(void)t;(void)slice;(void)level;}
@end

// ---- a pass encoded in parts ----
// A parallel encoder's parts are open together, each on a thread of its own; the runtime takes one open encoder a command buffer. So a part
// keeps its calls, and when the pass ends they are made in the parts' order on one encoder: one pass on the GPU, as on Apple's.
typedef void (^NBCall)(NBRenderEncoder *);
@interface NBPart : NBObject {
@public
 NSMutableArray *calls;   // NBCall, or an NSInvocation
 BOOL ended;
}
@end
@implementation NBPart
- (instancetype)init {if((self=[super init]))calls=[NSMutableArray array];return self;}
- (void)later:(NBCall)call {[calls addObject:[call copy]];}
- (void)endEncoding {ended=YES;}
- (void)insertDebugSignpost:(NSString *)s {(void)s;}
- (void)pushDebugGroup:(NSString *)s {(void)s;}
- (void)popDebugGroup {}
- (NSUInteger)tileWidth {return 0;}
- (NSUInteger)tileHeight {return 0;}
// what a scene calls for each of its draws
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)p {[self later:^(NBRenderEncoder *e){[e setRenderPipelineState:p];}];}
- (void)setDepthStencilState:(id<MTLDepthStencilState>)s {[self later:^(NBRenderEncoder *e){[e setDepthStencilState:s];}];}
- (void)setVertexBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o atIndex:(NSUInteger)i {[self later:^(NBRenderEncoder *e){[e setVertexBuffer:b offset:o atIndex:i];}];}
- (void)setFragmentBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o atIndex:(NSUInteger)i {[self later:^(NBRenderEncoder *e){[e setFragmentBuffer:b offset:o atIndex:i];}];}
- (void)setVertexBufferOffset:(NSUInteger)o atIndex:(NSUInteger)i {[self later:^(NBRenderEncoder *e){[e setVertexBufferOffset:o atIndex:i];}];}
- (void)setFragmentBufferOffset:(NSUInteger)o atIndex:(NSUInteger)i {[self later:^(NBRenderEncoder *e){[e setFragmentBufferOffset:o atIndex:i];}];}
- (void)setVertexTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i {[self later:^(NBRenderEncoder *e){[e setVertexTexture:t atIndex:i];}];}
- (void)setFragmentTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i {[self later:^(NBRenderEncoder *e){[e setFragmentTexture:t atIndex:i];}];}
- (void)setVertexSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i {[self later:^(NBRenderEncoder *e){[e setVertexSamplerState:s atIndex:i];}];}
- (void)setFragmentSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i {[self later:^(NBRenderEncoder *e){[e setFragmentSamplerState:s atIndex:i];}];}
- (void)drawPrimitives:(MTLPrimitiveType)t vertexStart:(NSUInteger)s vertexCount:(NSUInteger)n instanceCount:(NSUInteger)i baseInstance:(NSUInteger)b {
 [self later:^(NBRenderEncoder *e){[e drawPrimitives:t vertexStart:s vertexCount:n instanceCount:i baseInstance:b];}];
}
- (void)drawPrimitives:(MTLPrimitiveType)t vertexStart:(NSUInteger)s vertexCount:(NSUInteger)n instanceCount:(NSUInteger)i {
 [self drawPrimitives:t vertexStart:s vertexCount:n instanceCount:i baseInstance:0];
}
- (void)drawPrimitives:(MTLPrimitiveType)t vertexStart:(NSUInteger)s vertexCount:(NSUInteger)n {
 [self drawPrimitives:t vertexStart:s vertexCount:n instanceCount:1 baseInstance:0];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t indexCount:(NSUInteger)n indexType:(MTLIndexType)k indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o
                instanceCount:(NSUInteger)i baseVertex:(NSInteger)v baseInstance:(NSUInteger)bi {
 [self later:^(NBRenderEncoder *e){
  [e drawIndexedPrimitives:t indexCount:n indexType:k indexBuffer:b indexBufferOffset:o instanceCount:i baseVertex:v baseInstance:bi];
 }];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t indexCount:(NSUInteger)n indexType:(MTLIndexType)k indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o
                instanceCount:(NSUInteger)i {
 [self drawIndexedPrimitives:t indexCount:n indexType:k indexBuffer:b indexBufferOffset:o instanceCount:i baseVertex:0 baseInstance:0];
}
- (void)drawIndexedPrimitives:(MTLPrimitiveType)t indexCount:(NSUInteger)n indexType:(MTLIndexType)k indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o {
 [self drawIndexedPrimitives:t indexCount:n indexType:k indexBuffer:b indexBufferOffset:o instanceCount:1 baseVertex:0 baseInstance:0];
}
// what is handed over by address is the caller's again when the call returns: copied, or taken one by one
- (void)setVertexBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i {
 NSData *bytes=[NSData dataWithBytes:p length:n];[self later:^(NBRenderEncoder *e){[e setVertexBytes:bytes.bytes length:n atIndex:i];}];
}
- (void)setFragmentBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i {
 NSData *bytes=[NSData dataWithBytes:p length:n];[self later:^(NBRenderEncoder *e){[e setFragmentBytes:bytes.bytes length:n atIndex:i];}];
}
- (void)setVertexBuffers:(const id<MTLBuffer> __unsafe_unretained [])b offsets:(const NSUInteger [])o withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self setVertexBuffer:b[k] offset:o[k] atIndex:r.location+k];
}
- (void)setFragmentBuffers:(const id<MTLBuffer> __unsafe_unretained [])b offsets:(const NSUInteger [])o withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self setFragmentBuffer:b[k] offset:o[k] atIndex:r.location+k];
}
- (void)setVertexTextures:(const id<MTLTexture> __unsafe_unretained [])t withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self setVertexTexture:t[k] atIndex:r.location+k];
}
- (void)setFragmentTextures:(const id<MTLTexture> __unsafe_unretained [])t withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self setFragmentTexture:t[k] atIndex:r.location+k];
}
- (void)setVertexSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self setVertexSamplerState:s[k] atIndex:r.location+k];
}
- (void)setFragmentSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++)[self setFragmentSamplerState:s[k] atIndex:r.location+k];
}
- (void)setVertexSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s lodMinClamps:(const float [])a lodMaxClamps:(const float [])b withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++) {
  id<MTLSamplerState> one=s[k];const float low=a[k],high=b[k];const NSUInteger at=r.location+k;
  [self later:^(NBRenderEncoder *e){[e setVertexSamplerState:one lodMinClamp:low lodMaxClamp:high atIndex:at];}];
 }
}
- (void)setFragmentSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])s lodMinClamps:(const float [])a lodMaxClamps:(const float [])b withRange:(NSRange)r {
 for(NSUInteger k=0;k<r.length;k++) {
  id<MTLSamplerState> one=s[k];const float low=a[k],high=b[k];const NSUInteger at=r.location+k;
  [self later:^(NBRenderEncoder *e){[e setFragmentSamplerState:one lodMinClamp:low lodMaxClamp:high atIndex:at];}];
 }
}
- (void)setViewports:(const MTLViewport *)v count:(NSUInteger)count {
 NSData *bytes=[NSData dataWithBytes:v length:v?count*sizeof *v:0];
 [self later:^(NBRenderEncoder *e){[e setViewports:(const MTLViewport *)bytes.bytes count:count];}];
}
- (void)setScissorRects:(const MTLScissorRect *)r count:(NSUInteger)count {
 NSData *bytes=[NSData dataWithBytes:r length:r?count*sizeof *r:0];
 [self later:^(NBRenderEncoder *e){[e setScissorRects:(const MTLScissorRect *)bytes.bytes count:count];}];
}
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u {[self useResource:r usage:u stages:(MTLRenderStages)0];}
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u stages:(MTLRenderStages)s {[self later:^(NBRenderEncoder *e){[e use:r usage:u stages:s];}];}
- (void)useResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n usage:(MTLResourceUsage)u {
 for(NSUInteger k=0;k<n;k++)[self useResource:r[k] usage:u];
}
- (void)useResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n usage:(MTLResourceUsage)u stages:(MTLRenderStages)s {
 for(NSUInteger k=0;k<n;k++)[self useResource:r[k] usage:u stages:s];
}
- (void)useHeap:(id<MTLHeap>)h stages:(MTLRenderStages)s {[self later:^(NBRenderEncoder *e){[e heap:h stages:s];}];}
- (void)useHeap:(id<MTLHeap>)h {[self useHeap:h stages:(MTLRenderStages)0];}
- (void)useHeaps:(const id<MTLHeap> __unsafe_unretained [])h count:(NSUInteger)n {for(NSUInteger k=0;k<n;k++)[self useHeap:h[k]];}
- (void)useHeaps:(const id<MTLHeap> __unsafe_unretained [])h count:(NSUInteger)n stages:(MTLRenderStages)s {for(NSUInteger k=0;k<n;k++)[self useHeap:h[k] stages:s];}
- (void)memoryBarrierWithResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n afterStages:(MTLRenderStages)a beforeStages:(MTLRenderStages)b {
 (void)r;(void)n;(void)a;(void)b;
}
// every other call the encoder answers, as it is: numbers, objects and structures, nothing by address
- (BOOL)respondsToSelector:(SEL)selector {return [super respondsToSelector:selector] || [NBRenderEncoder instancesRespondToSelector:selector];}
- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector {
 return [NBRenderEncoder instanceMethodSignatureForSelector:selector]?:[super methodSignatureForSelector:selector];
}
- (void)forwardInvocation:(NSInvocation *)invocation {
 if(![NBRenderEncoder instancesRespondToSelector:invocation.selector]){[super forwardInvocation:invocation];return;}
 NSMethodSignature *signature=invocation.methodSignature;
 bool plain=signature.methodReturnType[0]=='v';
 for(NSUInteger k=2;k<signature.numberOfArguments;k++) {
  const char *type=[signature getArgumentTypeAtIndex:k];
  while(*type && strchr("rnNoORV",*type))type++;
  if(*type=='^' || *type=='*')plain=false;
 }
 if(!plain) {
  if(signature.methodReturnLength){NSMutableData *zeros=[NSMutableData dataWithLength:signature.methodReturnLength];[invocation setReturnValue:zeros.mutableBytes];}
  unanswered(sel_getName(invocation.selector));return;
 }
 invocation.target=nil;[invocation retainArguments];[calls addObject:invocation];
}
@end

@interface NBParallelEncoder : NBObject {
@public
 NBCommandBuffer *owner;
 MTLRenderPassDescriptor *pass;
 NSMutableArray *parts,*stores;
 BOOL ended;
}
@end
@implementation NBParallelEncoder
- (instancetype)init {if((self=[super init])){parts=[NSMutableArray array];stores=[NSMutableArray array];}return self;}
- (id<MTLRenderCommandEncoder>)renderCommandEncoder {
 NBPart *part=[NBPart new];
 @synchronized(parts){if(ended)return nil;[parts addObject:part];}
 return (id<MTLRenderCommandEncoder>)(id)part;
}
- (void)insertDebugSignpost:(NSString *)s {(void)s;}
- (void)pushDebugGroup:(NSString *)s {(void)s;}
- (void)popDebugGroup {}
- (void)store:(NBCall)call {@synchronized(parts){[stores addObject:[call copy]];}}
- (void)setColorStoreAction:(MTLStoreAction)a atIndex:(NSUInteger)i {[self store:^(NBRenderEncoder *e){[e setColorStoreAction:a atIndex:i];}];}
- (void)setDepthStoreAction:(MTLStoreAction)a {[self store:^(NBRenderEncoder *e){[e setDepthStoreAction:a];}];}
- (void)setStencilStoreAction:(MTLStoreAction)a {[self store:^(NBRenderEncoder *e){[e setStencilStoreAction:a];}];}
- (void)setColorStoreActionOptions:(MTLStoreActionOptions)o atIndex:(NSUInteger)i {(void)o;(void)i;}
- (void)setDepthStoreActionOptions:(MTLStoreActionOptions)o {(void)o;}
- (void)setStencilStoreActionOptions:(MTLStoreActionOptions)o {(void)o;}
// Each part begins with an encoder's own state, not with what the part before it left. (What that bound may stay: a draw binds what it reads.)
- (void)begin:(NBRenderEncoder *)e {
 NSUInteger w=pass.renderTargetWidth,h=pass.renderTargetHeight;
 for(unsigned i=0;i<10 && !(w && h);i++) {
  MTLRenderPassAttachmentDescriptor *a=i<8?(MTLRenderPassAttachmentDescriptor *)pass.colorAttachments[i]:i==8?(MTLRenderPassAttachmentDescriptor *)pass.depthAttachment
                                                                                                   :(MTLRenderPassAttachmentDescriptor *)pass.stencilAttachment;
  if(a.texture){w=MAX(a.texture.width>>a.level,(NSUInteger)1);h=MAX(a.texture.height>>a.level,(NSUInteger)1);}
 }
 if(w && h){[e setViewport:(MTLViewport){0,0,(double)w,(double)h,0,1}];[e setScissorRect:(MTLScissorRect){0,0,w,h}];}
 [e setCullMode:MTLCullModeNone];[e setFrontFacingWinding:MTLWindingClockwise];[e setTriangleFillMode:MTLTriangleFillModeFill];
 [e setDepthStencilState:nil];[e setDepthBias:0 slopeScale:0 clamp:0];[e setDepthClipMode:MTLDepthClipModeClip];[e setStencilReferenceValue:0];
 [e setBlendColorRed:0 green:0 blue:0 alpha:0];
 if(pass.visibilityResultBuffer)[e setVisibilityResultMode:MTLVisibilityResultModeDisabled offset:0];
}
- (void)endEncoding {
 @synchronized(parts){if(ended){[owner refuse:@"endEncoding twice"];return;}ended=YES;}
 NBRenderEncoder *encoder=(NBRenderEncoder *)(id)[owner renderCommandEncoderWithDescriptor:pass];
 if(!encoder)return;
 encoder.label=self.label;
 BOOL first=YES;
 for(NBPart *part in parts) {
  if(!part->ended){[owner refuse:@"a parallel pass ended before one of its encoders"];break;}
  if(!first)[self begin:encoder];
  first=NO;
  for(id call in part->calls){if([call isKindOfClass:[NSInvocation class]])[(NSInvocation *)call invokeWithTarget:encoder];else ((NBCall)call)(encoder);}
  [part->calls removeAllObjects];
 }
 for(NBCall call in stores)call(encoder);
 [encoder endEncoding];
}
@end

// ---- command buffers ----
@implementation NBCommandBuffer (Metal3D)
- (id<MTLParallelRenderCommandEncoder>)parallelRenderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)d {
 if(self.committed){[self refuse:@"parallelRenderCommandEncoder after commit"];return nil;}
 NBParallelEncoder *encoder=[NBParallelEncoder new];encoder->owner=self;encoder->pass=[d copy];
 return (id<MTLParallelRenderCommandEncoder>)(id)encoder;
}
@end

// ---- Metal source ----
// newLibraryWithSource: The base class compiles in MTLCompilerService and keeps the answer in functions of its own, which this driver does
// not know ("foreign function"). The same compiler (MTLCompiler.framework, in the shared cache) answers a request in this process with a
// metallib, loaded like any other: request 13, two u64 lengths, the source padded with NULs to a multiple of 4 bytes, the compiler's
// arguments. The answer comes to a block before the call returns: a header whose u32s at 8 and 12 are its own size and that of the
// warnings after it, then the metallib. One service a process, one request at a time, on a stack of 16 MiB: the compiler recurses deeply
// and a dispatch worker's 512 KiB are too few. (AdrenoMetal; tinygrad's runtime/ops_metal.py makes the same request on macOS 12 to 15.)
// Answers are kept on disk beside the pipelines' cache, by the compiler's UUID and the request's bytes.
typedef void (^NBCodeGenReply)(int32_t status,const void *reply,size_t length,const char *message);
static void *runBlock(void *block) {@autoreleasepool {((__bridge void (^)(void))block)();}return nullptr;}
static void onLargeStack(void (^body)(void)) {
 pthread_attr_t attr;pthread_t thread;
 if(pthread_attr_init(&attr)){body();return;}
 const bool made=!pthread_attr_setstacksize(&attr,16u<<20) && !pthread_create(&thread,&attr,runBlock,(__bridge void *)body);
 pthread_attr_destroy(&attr);
 if(made)pthread_join(thread,nullptr);else body();
}
static std::string compiledSourcePath(const unsigned char uuid[16],uint32_t type,const std::vector<uint8_t> &request) {
 if(gJournalPath.empty())return {};
 std::string directory=gJournalPath.substr(0,gJournalPath.rfind('/'))+"/source";
 if(mkdir(directory.c_str(),0755) && errno!=EEXIST)return {};
 CC_SHA256_CTX context;unsigned char key[CC_SHA256_DIGEST_LENGTH];
 CC_SHA256_Init(&context);CC_SHA256_Update(&context,uuid,16);if(type!=13)CC_SHA256_Update(&context,&type,sizeof type);CC_SHA256_Update(&context,request.data(),(CC_LONG)request.size());CC_SHA256_Final(key,&context);
 char name[2*CC_SHA256_DIGEST_LENGTH+1];
 for(int i=0;i<CC_SHA256_DIGEST_LENGTH;i++)snprintf(name+2*i,3,"%02x",key[i]);
 return directory+"/"+name;
}
// A request to the system's compiler: type 13 is a source, 14 a library stitched of functions. What it answered is kept (compiledSourcePath).
static NSData *codeGenRequest(uint32_t type,const std::vector<uint8_t> &request,const char *what,NSString **warnings,NSString **failure) {
 static void *service;
 static void (*build)(void *,void *,uint32_t,const void *,size_t,NBCodeGenReply);
 static unsigned char uuid[16];
 static dispatch_once_t once;static std::mutex lock;
 dispatch_once(&once,^{
  void *library=dlopen("/System/Library/PrivateFrameworks/MTLCompiler.framework/MTLCompiler",RTLD_NOW);
  void *(*create)(const char *)=library?(void *(*)(const char *))dlsym(library,"MTLCodeGenServiceCreate"):nullptr;
  build=library?(void (*)(void *,void *,uint32_t,const void *,size_t,NBCodeGenReply))dlsym(library,"MTLCodeGenServiceBuildRequest"):nullptr;
  service=create && build?create("native-metal"):nullptr;
  NBLOG(@"native-metal: the system's Metal compiler: library %d, service %d%s%s",library!=nullptr,service!=nullptr,library?"":": ",library?"":dlerror());
  Dl_info info;
  if(build && dladdr((const void *)build,&info) && info.dli_fbase) {
   const mach_header_64 *header=(const mach_header_64 *)info.dli_fbase;const uint8_t *command=(const uint8_t *)(header+1);
   for(uint32_t i=0;i<header->ncmds;i++,command+=((const load_command *)command)->cmdsize)
    if(((const load_command *)command)->cmd==LC_UUID){memcpy(uuid,((const uuid_command *)command)->uuid,16);break;}
  }
 });
 if(!service){*failure=@"the system's Metal compiler is not available";return nil;}
 const std::string path=compiledSourcePath(uuid,type,request);
 if(!path.empty()) {
  NSData *kept=[NSData dataWithContentsOfFile:@(path.c_str())];
  if(kept.length>4 && !memcmp(kept.bytes,"MTLB",4)){*warnings=nil;*failure=nil;return kept;}
 }
 __block NSData *metallib=nil;__block NSString *warned=nil,*message=nil;__block bool called=false;
 const uint8_t *requestBytes=request.data();const size_t requestLength=request.size();
 const uint64_t began=nowUs();
 {
  std::lock_guard<std::mutex> guard(lock);
  onLargeStack(^{build(service,nullptr,type,requestBytes,requestLength,^(int32_t status,const void *reply,size_t length,const char *why) {
   called=true;
   uint32_t header=0,warning=0;
   if(reply && length>=16){memcpy(&header,(const uint8_t *)reply+8,4);memcpy(&warning,(const uint8_t *)reply+12,4);}
   if(status || !reply || length<16 || (uint64_t)header+warning>=length) {
    message=why && *why?@(why):[NSString stringWithFormat:@"the Metal compiler failed (status %d, %zu bytes)",status,length];
    return;
   }
   if(warning)warned=[[NSString alloc] initWithBytes:(const uint8_t *)reply+header length:warning encoding:NSUTF8StringEncoding];
   metallib=[NSData dataWithBytes:(const uint8_t *)reply+header+warning length:length-header-warning];
   if(metallib.length<4 || memcmp(metallib.bytes,"MTLB",4)) {
    const uint32_t *words=(const uint32_t *)reply;
    message=[NSString stringWithFormat:@"the Metal compiler's answer is no metallib (%zu bytes: %08x %08x %08x %08x)",length,words[0],words[1],words[2],words[3]];
   }
  });});
 }
 if(!called)message=@"the Metal compiler did not answer";
 static std::atomic<int> told{0};
 if(told++<16)NBLOG(@"native-metal: %s, a request of %zu bytes: %s after %llu us",what,requestLength,message?"refused":"compiled",(unsigned long long)(nowUs()-began));
 *warnings=warned.length?warned:nil;*failure=message;
 if(message)return nil;
 if(!path.empty()) {
  const std::string temporary=path+"."+std::to_string(getpid())+"."+std::to_string(pthread_mach_thread_np(pthread_self()));
  if(![metallib writeToFile:@(temporary.c_str()) atomically:NO] || rename(temporary.c_str(),path.c_str()))unlink(temporary.c_str());
 }
 return metallib;
}
static NSData *compileMetalSource(NSString *source,NSString *arguments,NSString **warnings,NSString **failure) {
 NSData *text=[source dataUsingEncoding:NSUTF8StringEncoding];
 const char *options=arguments.UTF8String;
 const uint64_t sourceBytes=(text.length+1+3)&~uint64_t(3),optionBytes=strlen(options)+1;
 std::vector<uint8_t> request(16+sourceBytes+optionBytes,0);
 memcpy(request.data(),&sourceBytes,8);memcpy(request.data()+8,&optionBytes,8);
 memcpy(request.data()+16,text.bytes,text.length);memcpy(request.data()+16+sourceBytes,options,optionBytes);
 return codeGenRequest(13,request,"Metal source",warnings,failure);
}
static NSString *compileArgument(NSString *text) {
 if([text rangeOfCharacterFromSet:[NSCharacterSet characterSetWithCharactersInString:@" \t\"\\'"]].location==NSNotFound)return text;
 NSString *escaped=[[text stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"] stringByReplacingOccurrencesOfString:@"\"" withString:@"\\\""];
 return [NSString stringWithFormat:@"\"%@\"",escaped];
}
@protocol NBOriginalCompileOptions
- (NSString *)additionalCompilerArguments;
@end
// The compiler's arguments for a set of options: the language version (iOS 16's compiler knows up to 3.0), fast math, invariance, size,
// the macros, and a module cache in this process's own temporary directory, which a sandboxed app may write.
static NSString *compileArguments(MTLCompileOptions *options) {
 NSMutableArray<NSString *> *arguments=[NSMutableArray arrayWithObjects:@"--driver-mode=metal",@"-x",@"metal",nil];
 const NSUInteger newest=3u<<16,asked=options?(NSUInteger)options.languageVersion:newest,version=asked?std::min(asked,newest):newest;
 [arguments addObject:[NSString stringWithFormat:version>=newest?@"-std=metal%u.%u":@"-std=ios-metal%u.%u",(unsigned)(version>>16),(unsigned)(version&0xffff)]];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
 [arguments addObject:!options || options.fastMathEnabled?@"-ffast-math":@"-fno-fast-math"];
#pragma clang diagnostic pop
 if(options.preserveInvariance)[arguments addObject:@"-fpreserve-invariance"];
 if([options respondsToSelector:@selector(optimizationLevel)] && options.optimizationLevel==MTLLibraryOptimizationLevelSize)[arguments addObject:@"-Os"];
 [options.preprocessorMacros enumerateKeysAndObjectsUsingBlock:^(NSString *name,NSObject *value,BOOL *) {
  [arguments addObject:compileArgument([NSString stringWithFormat:@"-D%@=%@",name,value])];
 }];
 // SPI: Core Image compiles an app's kernels with its own header before them and the macros that header needs (metal53)
 if([(id)options respondsToSelector:@selector(additionalCompilerArguments)]) {
  NSString *more=[(id<NBOriginalCompileOptions>)(id)options additionalCompilerArguments];
  if([more isKindOfClass:[NSString class]] && more.length)[arguments addObject:more];
 }
 [arguments addObject:compileArgument([@"-fmodules-cache-path=" stringByAppendingString:[NSTemporaryDirectory() stringByAppendingPathComponent:@"sweet-msl"]])];
 return [arguments componentsJoinedByString:@" "];
}

// ---- stitched libraries (metal51) ----
/*
 * Core Image makes its kernels by stitching: it takes the functions of its kernel libraries (ci_stdlib, ci_filters) by name, writes a graph
 * of them and asks for a library of it. Messages does so for its icons, Photos for every edit. The metallib's lists and the compiler's
 * request are AdrenoMetal's (NativeBridgeMetalFrontend.mm, MIT). A metallib: its function list at the u64 at 24, its bitcode section
 * at the u64s at 72 (offset) and 80 (size); the list a u32 count, then for each entry its u32 size and tags (a fourcc, a u16 length, the
 * bytes) up to ENDT.
 */
struct NBLibraryEntry {std::string name;int type=-1;uint64_t bytes=0,offset=0;bool sized=false,placed=false;};
static bool forEachLibraryEntry(NBLibrary *library,const std::function<bool(const NBLibraryEntry &)> &visit) {
 const uint8_t *file=library.bytes;const size_t length=library.length;
 if(!file || length<88 || memcmp(file,"MTLB",4))return false;
 uint64_t listAt;memcpy(&listAt,file+24,8);
 if(listAt>length-4)return false;
 uint32_t count;memcpy(&count,file+listAt,4);
 size_t at=listAt+4;
 for(uint32_t i=0;i<count;i++) {
  uint32_t size;if(at>length-4)return false;memcpy(&size,file+at,4);
  if(size<8 || size>length-at)return false;
  const size_t end=at+size;NBLibraryEntry entry;
  for(size_t t=at+4;t+4<=end && memcmp(file+t,"ENDT",4);) {
   if(t+6>end)return false;
   uint16_t n;memcpy(&n,file+t+4,2);const uint8_t *v=file+t+6;
   if(n>end-(t+6))return false;
   if(!memcmp(file+t,"NAME",4))entry.name.assign((const char *)v,strnlen((const char *)v,n));
   else if(!memcmp(file+t,"TYPE",4) && n>=1)entry.type=v[0];
   else if(!memcmp(file+t,"MDSZ",4) && n>=8){memcpy(&entry.bytes,v,8);entry.sized=true;}
   else if(!memcmp(file+t,"OFFT",4) && n>=24){memcpy(&entry.offset,v+16,8);entry.placed=true;}
   t+=6+n;
  }
  if(!visit(entry))return true;
  at=end;
 }
 return true;
}
// The metallib's own bytes: of a universal file, its AIR part.
static void libraryAirBytes(NBLibrary *library,id storage,const void *bytes,size_t length) {
 const uint8_t *file=(const uint8_t *)bytes;
 library.storage=storage;library.bytes=file;library.length=length;
 if(length<8 || memcmp(file,"\xca\xfe\xba\xbe",4))return;
 auto word=[&](size_t at) {return ((uint32_t)file[at]<<24)|((uint32_t)file[at+1]<<16)|((uint32_t)file[at+2]<<8)|file[at+3];};
 const uint32_t count=word(4);
 if(count>(length-8)/20)return;
 for(uint32_t i=0;i<count;i++) {
  const size_t at=8+20*(size_t)i;
  if(word(at)!=0x01000017)continue;
  const size_t offset=word(at+8),size=word(at+12);
  if(offset>length || size>length-offset)return;
  library.bytes=file+offset;library.length=size;return;
 }
}
// A function's wrapped bitcode.
static NSData *functionBitcode(NBFunction *function) {
 NBLibrary *library=function.library;const char *wanted=function.name.UTF8String;
 if(!library.bytes || !wanted || library.length<88)return nil;
 uint64_t section,sectionSize;memcpy(&section,library.bytes+72,8);memcpy(&sectionSize,library.bytes+80,8);
 if(section>library.length || sectionSize>library.length-section)return nil;
 NSData *found=nil;
 forEachLibraryEntry(library,[&](const NBLibraryEntry &e) {
  if(e.name!=wanted)return true;
  if(e.sized && e.placed && e.offset<=sectionSize && e.bytes<=sectionSize-e.offset)
   found=[NSData dataWithBytes:library.bytes+section+e.offset length:(NSUInteger)e.bytes];
  return false;
 });
 return found;
}
// A kernel library (byte 10 of the metallib, its kind, is 1) names no function to Metal, but answers one by name, of function type 4: its
// entries of TYPE 5. Such a function has no object in the runtime: it is only stitched.
static NBFunction *ciKernelFunction(NBLibrary *library,NSString *name) {
 const char *wanted=name.UTF8String;
 if(!library.bytes || !wanted || library.length<88 || library.bytes[10]!=1)return nil;
 NBFunction *found=nil;
 forEachLibraryEntry(library,[&](const NBLibraryEntry &e) {
  if(e.name!=wanted)return true;
  if(e.type==5){found=[NBFunction new];found.name=name;found.functionType=(MTLFunctionType)4;found.library=library;}
  return false;
 });
 return found;
}
// The type of a function of the runtime: visible functions (TYPE 4 in the metallib) and intersection functions have none there.
static MTLFunctionType functionTypeOf(NBLibrary *library,NSString *name,const NmbFunction *handle) {
 uint64_t type=nmb_function_type(handle);const char *wanted=name.UTF8String;
 if(!type && wanted)forEachLibraryEntry(library,[&](const NBLibraryEntry &e) {
  if(e.name!=wanted)return true;
  type=e.type==4?MTLFunctionTypeVisible:e.type==6?MTLFunctionTypeIntersection:0;return false;
 });
 return (MTLFunctionType)type;
}
/*
 * What a stitchable function returns and takes (metal53): Core Image asks it of each function of an app's own kernels (CIKernelLibrary,
 * CIKernelReflection), as MTLType and MTLArgument objects. Metal's own library class reads them out of the metallib, so it is asked: a
 * library of _MTLLibrary over the same bytes, and its function. They are asked for nothing else and never reach a pipeline.
 */
@protocol NBSystemLibrary
- (id)newFunctionWithNameInternal:(NSString *)name;
@end
@protocol NBSystemFunction
- (id)returnType;
- (NSArray *)arguments;
@end
typedef id (*NBSystemNewLibrary)(id,SEL,dispatch_data_t,NSError **) NS_RETURNS_RETAINED;
static id<NBSystemLibrary> systemLibrary(NBLibrary *library) {
 static char key;
 @synchronized(library) {
  id kept=objc_getAssociatedObject(library,&key);
  if(!kept && library.bytes) {
   Class base=objc_getClass("_MTLDevice");const SEL make=@selector(newLibraryWithData:error:);
   id storage=library.storage;NSError *error=nil;
   dispatch_data_t data=dispatch_data_create(library.bytes,library.length,nullptr,^{(void)storage;});
   if(base && class_getInstanceMethod(base,make))kept=((NBSystemNewLibrary)class_getMethodImplementation(base,make))((id)gDeviceObject,make,data,&error);
   if(![kept respondsToSelector:@selector(newFunctionWithNameInternal:)]) {
    NBLOG(@"native-metal: no library of the system's for %zu bytes of kernels: %@",library.length,error.localizedDescription);kept=[NSNull null];
   }
   objc_setAssociatedObject(library,&key,kept,OBJC_ASSOCIATION_RETAIN);
  }
  return kept==[NSNull null]?nil:kept;
 }
}
static id<NBSystemFunction> systemFunction(NBFunction *function) {
 static char key;
 if((function.functionType!=(MTLFunctionType)4 && function.functionType!=MTLFunctionTypeVisible) || !function.library || !function.name)return nil;
 @synchronized(function) {
  id kept=objc_getAssociatedObject(function,&key);
  if(!kept) {
   kept=[systemLibrary(function.library) newFunctionWithNameInternal:function.name];
   if(![kept respondsToSelector:@selector(returnType)] || ![kept respondsToSelector:@selector(arguments)])kept=[NSNull null];
   objc_setAssociatedObject(function,&key,kept,OBJC_ASSOCIATION_RETAIN);
  }
  return kept==[NSNull null]?nil:kept;
 }
}
@implementation NBLibrary (Stitching)
- (NSArray<NSString *> *)externFunctionNames {
 NSMutableArray<NSString *> *names=[NSMutableArray array];
 forEachLibraryEntry(self,[&](const NBLibraryEntry &e) {
  NSString *name=e.type==5 && !e.name.empty()?@(e.name.c_str()):nil;if(name)[names addObject:name];
  return true;
 });
 static std::atomic<int> told{0};
 if(told++<8)NBLOG(@"native-metal: a library of %zu bytes, kind %d, names %lu functions for stitching",self.length,self.bytes && self.length>10?self.bytes[10]:-1,(unsigned long)names.count);
 return names;
}
- (id<MTLFunction>)newExternFunctionWithName:(NSString *)name {return (id<MTLFunction>)ciKernelFunction(self,name);}
- (id<MTLFunction>)newFunctionWithNameInternal:(NSString *)name {return [(id<MTLLibrary>)self newFunctionWithName:name];}
@end
@implementation NBFunction (Stitching)
- (id)returnType {return [systemFunction(self) returnType];}
- (NSArray *)arguments {return [systemFunction(self) arguments];}
- (NSArray *)importedLibraries {return nil;}
// SPI of the stitching path: 32 bytes that tell this function from the process's others.
- (const void *)bitCodeHash {
 @synchronized(self) {
  NSData *kept=objc_getAssociatedObject(self,@selector(bitCodeHash));
  if(!kept) {
   NSData *text=[[NSString stringWithFormat:@"%@#%p",self.name,(void *)self.library.bytes] dataUsingEncoding:NSUTF8StringEncoding];
   NSMutableData *digest=[NSMutableData dataWithLength:CC_SHA256_DIGEST_LENGTH];
   CC_SHA256(text.bytes,(CC_LONG)text.length,(unsigned char *)digest.mutableBytes);
   kept=digest;objc_setAssociatedObject(self,@selector(bitCodeHash),kept,OBJC_ASSOCIATION_RETAIN);
  }
  return kept.bytes;
 }
}
@end
// The target's own _MTLDevice method that writes stitching graphs as the text its compiler reads.
@protocol NBOriginalStitching
- (NSString *)newDagStringWithGraphs:(NSArray *)graphs;
@end

// ---- the device ----
// Categories' methods are in the class's method list, which native_bridge_metal_open copies into the device's class.
@implementation NBDeviceMethods (Metal3D)
- (id<MTLLibrary>)newLibraryWithSource:(NSString *)source options:(MTLCompileOptions *)options error:(NSError **)error {
 if(error)*error=nil;
 if(!source){if(error)*error=nbError(@"no source");return nil;}
 if(options.libraryType==MTLLibraryTypeDynamic) {
  unanswered("a dynamic library from source");
  if(error)*error=[NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorUnsupported userInfo:@{NSLocalizedDescriptionKey:@"dynamic libraries are not supported"}];
  return nil;
 }
 NSString *warnings=nil,*failure=nil;
 NSData *metallib=compileMetalSource(source,compileArguments(options),&warnings,&failure);
 if(!metallib) {
  NBLOG(@"native-metal: newLibraryWithSource: %@",[failure substringToIndex:MIN(failure.length,(NSUInteger)300)]);
  if(error)*error=[NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorCompileFailure userInfo:@{NSLocalizedDescriptionKey:failure?:@"refused"}];
  return nil;
 }
 dispatch_data_t data=dispatch_data_create(metallib.bytes,metallib.length,nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
 id<MTLLibrary> library=[(id<MTLDevice>)self newLibraryWithData:data error:error];
 // As Metal does: a library compiled with warnings comes with them as an error.
 if(library && warnings && error)
  *error=[NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorCompileWarning userInfo:@{NSLocalizedDescriptionKey:warnings}];
 return library;
}
- (void)newLibraryWithSource:(NSString *)source options:(MTLCompileOptions *)options completionHandler:(MTLNewLibraryCompletionHandler)handler {
 MTLCompileOptions *copy=[options copy];NSString *text=[source copy];id device=self;
 dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
  NSError *error=nil;id<MTLLibrary> library=[(id<MTLDevice>)device newLibraryWithSource:text options:copy error:&error];
  if(handler)handler(library,error);
 });
}
// The request, as Metal's own MTLLibraryBuilder writes it: u32 tags, 'dag ' and the graphs' text ended by a NUL, 'numf' and how many
// functions, then for each 'bitc', the u32 size and its wrapped bitcode. (Later compilers read three more tags after them; an older one is
// not disturbed by them.)
- (id<MTLLibrary>)newLibraryWithDAG:(NSString *)dag functions:(NSArray *)functions error:(NSError **)error {
 if(error)*error=nil;
 if(!dag.length || !functions.count){if(error)*error=nbError(@"a stitched library needs graphs and functions");return nil;}
 std::vector<uint8_t> request;
 auto word=[&](uint32_t v){const uint8_t *b=(const uint8_t *)&v;request.insert(request.end(),b,b+4);};
 const char *text=dag.UTF8String;
 word(0x64616720 /* 'dag ' */);request.insert(request.end(),text,text+strlen(text)+1);
 word(0x6e756d66 /* 'numf' */);word((uint32_t)functions.count);
 for(id function in functions) {
  NSData *bitcode=[function isKindOfClass:[NBFunction class]]?functionBitcode((NBFunction *)function):nil;
  if(!bitcode) {
   NBLOG(@"native-metal: stitched library: function %@ has no bitcode here",[(id<MTLFunction>)function name]);
   if(error)*error=nbError([NSString stringWithFormat:@"stitched function %@ has no bitcode here",[(id<MTLFunction>)function name]]);return nil;
  }
  word(0x62697463 /* 'bitc' */);word((uint32_t)bitcode.length);
  const uint8_t *b=(const uint8_t *)bitcode.bytes;request.insert(request.end(),b,b+bitcode.length);
 }
 word(0x6e756d73 /* 'nums' */);word(0);word(0x7074666d /* 'ptfm' */);word(0);word(0x61726964 /* 'arid' */);word(0);
 NSString *warnings=nil,*failure=nil;
 NSData *metallib=codeGenRequest(14,request,"stitched library",&warnings,&failure);
 if(!metallib) {
  NBLOG(@"native-metal: stitched library: %@",[failure substringToIndex:MIN(failure.length,(NSUInteger)300)]);
  if(error)*error=[NSError errorWithDomain:MTLLibraryErrorDomain code:MTLLibraryErrorCompileFailure userInfo:@{NSLocalizedDescriptionKey:failure?:@"refused"}];
  return nil;
 }
 dispatch_data_t data=dispatch_data_create(metallib.bytes,metallib.length,nullptr,DISPATCH_DATA_DESTRUCTOR_DEFAULT);
 return [(id<MTLDevice>)self newLibraryWithData:data error:error];
}
- (void)newLibraryWithDAG:(NSString *)dag functions:(NSArray *)functions completionHandler:(MTLNewLibraryCompletionHandler)handler {
 NSString *text=[dag copy];NSArray *list=[functions copy];NBDeviceMethods *device=(NBDeviceMethods *)self;
 dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
  NSError *error=nil;id<MTLLibrary> library=[device newLibraryWithDAG:text functions:list error:&error];if(handler)handler(library,error);
 });
}
- (id<MTLLibrary>)newLibraryWithStitchedDescriptor:(MTLStitchedLibraryDescriptor *)d error:(NSError **)error {
 if(![self respondsToSelector:@selector(newDagStringWithGraphs:)]) {
  unanswered("newLibraryWithStitchedDescriptor: without the system's newDagStringWithGraphs:");
  if(error)*error=nbError(@"no text for the stitching graphs");return nil;
 }
 return [self newLibraryWithDAG:d.functionGraphs.count?[(id<NBOriginalStitching>)(id)self newDagStringWithGraphs:d.functionGraphs]:nil functions:d.functions error:error];
}
// metal53: Core Image's own way in (iOS 16.7: newLibraryWithDescriptorSPI:error:). Each of the system's variants ends in this one, whose
// original reads the functions' libraryData, a C++ object only Metal's classes have: the end of Messages' and our test's process (round 95).
- (id<MTLLibrary>)newLibraryWithStitchedDescriptor:(MTLStitchedLibraryDescriptor *)d destinationBinaryArchive:(id<MTLBinaryArchive>)archive error:(NSError **)error {
 (void)archive;return [(id<MTLDevice>)self newLibraryWithStitchedDescriptor:d error:error];
}
- (id<MTLLibrary>)newLibraryWithStitchedDescriptorSPI:(MTLStitchedLibraryDescriptor *)d error:(NSError **)error {
 return [(id<MTLDevice>)self newLibraryWithStitchedDescriptor:d error:error];
}
// The way before stitching, of the same libraryData: refused, and Core Image says which kernel it could not make.
- (id<MTLLibrary>)newLibraryWithCIFilters:(NSArray *)functions imageFilterFunctionInfo:(const void *)info error:(NSError **)error {
 (void)functions;(void)info;unanswered("newLibraryWithCIFilters: (Core Image's kernels before stitching)");
 if(error)*error=nbError(@"image filter libraries are not supported");return nil;
}
- (void)newLibraryWithStitchedDescriptor:(MTLStitchedLibraryDescriptor *)d completionHandler:(MTLNewLibraryCompletionHandler)handler {
 MTLStitchedLibraryDescriptor *copy=[d copy];id device=self;
 dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
  NSError *error=nil;id<MTLLibrary> library=[(id<MTLDevice>)device newLibraryWithStitchedDescriptor:copy error:&error];if(handler)handler(library,error);
 });
}
- (id<MTLSharedEvent>)newSharedEventWithOptions:(NSUInteger)options {(void)options;return [(id<MTLDevice>)self newSharedEvent];}
- (NSUInteger)minimumTextureBufferAlignmentForPixelFormat:(MTLPixelFormat)format {return [(id<MTLDevice>)self minimumLinearTextureAlignmentForPixelFormat:format];}
- (MTLSizeAndAlign)heapTextureSizeAndAlignWithDescriptor:(MTLTextureDescriptor *)d {
 NmbTextureDescriptor descriptor;uint64_t answer[2]={0,0};
 if(textureDescriptor(d,&descriptor,true) && !nmb_device_heap_texture_size_and_align(gDevice,&descriptor,answer))
  NBLOG(@"native-metal: heap texture size (fmt %lu %lux%lu) refused: %@",(unsigned long)d.pixelFormat,(unsigned long)d.width,(unsigned long)d.height,lastError());
 return (MTLSizeAndAlign){(NSUInteger)answer[0],(NSUInteger)answer[1]};
}
- (MTLSizeAndAlign)heapBufferSizeAndAlignWithLength:(NSUInteger)length options:(MTLResourceOptions)options {
 uint64_t answer[2]={0,0};
 if(!nmb_device_heap_buffer_size_and_align(gDevice,length,(uint64_t)options,answer))NBLOG(@"native-metal: heap buffer size refused: %@",lastError());
 return (MTLSizeAndAlign){(NSUInteger)answer[0],(NSUInteger)answer[1]};
}
// The GPU's memory is the process's own: what the kernel counts against it.
- (NSUInteger)currentAllocatedSize {
 task_vm_info_data_t info;mach_msg_type_number_t count=TASK_VM_INFO_COUNT;
 return task_info(mach_task_self(),TASK_VM_INFO,(task_info_t)&info,&count)==KERN_SUCCESS?(NSUInteger)info.phys_footprint:0;
}
- (NSUInteger)recommendedMaxWorkingSetSize {
 uint64_t bytes=0;size_t size=sizeof bytes;
 return sysctlbyname("hw.memsize",&bytes,&size,nullptr,0)?(NSUInteger)(1024u<<20):(NSUInteger)(bytes/4);
}
- (id<MTLArgumentEncoder>)newArgumentEncoderWithArguments:(NSArray<MTLArgumentDescriptor *> *)arguments {
 std::vector<NmbArgumentDescriptor> list;
 for(MTLArgumentDescriptor *a in arguments)
  list.push_back({(uint64_t)a.dataType,(uint64_t)a.index,(uint64_t)a.arrayLength,(uint64_t)a.access,(uint64_t)a.textureType,(uint64_t)a.constantBlockAlignment});
 return argumentEncoderOf(list,"newArgumentEncoderWithArguments");
}
- (void)sampleTimestamps:(MTLTimestamp *)cpu gpuTimestamp:(MTLTimestamp *)gpu {
 const uint64_t now=clock_gettime_nsec_np(CLOCK_UPTIME_RAW);if(cpu)*cpu=now;if(gpu)*gpu=now;   // the times of a command buffer are the host's
}
- (NSArray *)counterSets {return nil;}
- (BOOL)supportsCounterSampling:(NSUInteger)point {(void)point;return NO;}
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d error:(NSError **)error {
 return [(id<MTLDevice>)self newComputePipelineStateWithDescriptor:d options:MTLPipelineOptionNone reflection:nil error:error];
}
- (void)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d completionHandler:(MTLNewComputePipelineStateCompletionHandler)handler {
 MTLComputePipelineDescriptor *copy=[d copy];id device=self;
 dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
  NSError *error=nil;id<MTLComputePipelineState> state=[(id<MTLDevice>)device newComputePipelineStateWithDescriptor:copy options:MTLPipelineOptionNone reflection:nil error:&error];
  if(handler)handler(state,error);
 });
}
// What this driver has nothing for: said, and nil, as Metal answers on a GPU without it. (The base class's own would make objects of Apple's.)
- (id<MTLIndirectCommandBuffer>)newIndirectCommandBufferWithDescriptor:(MTLIndirectCommandBufferDescriptor *)d maxCommandCount:(NSUInteger)count options:(MTLResourceOptions)options {
 (void)d;(void)count;(void)options;unanswered("newIndirectCommandBufferWithDescriptor:");return nil;
}
- (id<MTLDynamicLibrary>)newDynamicLibrary:(id<MTLLibrary>)library error:(NSError **)error {
 (void)library;unanswered("newDynamicLibrary:");if(error)*error=nbError(@"dynamic libraries are not supported");return nil;
}
- (id<MTLDynamicLibrary>)newDynamicLibraryWithURL:(NSURL *)url error:(NSError **)error {
 (void)url;unanswered("newDynamicLibraryWithURL:");if(error)*error=nbError(@"dynamic libraries are not supported");return nil;
}
- (id<MTLCounterSampleBuffer>)newCounterSampleBufferWithDescriptor:(MTLCounterSampleBufferDescriptor *)d error:(NSError **)error {
 (void)d;unanswered("newCounterSampleBufferWithDescriptor:");if(error)*error=nbError(@"counters are not supported");return nil;
}
- (id<MTLRasterizationRateMap>)newRasterizationRateMapWithDescriptor:(MTLRasterizationRateMapDescriptor *)d {
 (void)d;unanswered("newRasterizationRateMapWithDescriptor:");return nil;
}
@end
